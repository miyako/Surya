// Behavioural port of surya v0.24.1 recognition and layout predictors
// (surya/recognition/__init__.py, surya/layout/__init__.py, Apache-2.0).
#include "surya/processor.hpp"

#include <algorithm>
#include <cmath>
#include <set>

#include "surya/parser.hpp"
#include "surya/pdf.hpp"
#include "surya/render.hpp"

namespace surya {
namespace {

constexpr int kOcrTokens = 12288, kLayoutTokens = 3072, kBlockTokens = 8192, kTableCount = 1024;
constexpr int kCropPad = 4;

double round2(double v) { return std::round(v * 100) / 100; }

bool has_repeat(const std::string& text) { return detect_repeat(text) || (text.size() > 50 && detect_repeat(text, 50)); }

bool only_blank(const std::string& text) { return text.find_first_not_of(" \t\r\n") == std::string::npos; }

class PageProcessor {
public:
    PageProcessor(InferenceBackend& backend, const ProcessOptions& options, const CancelToken& cancel, json& warnings)
        : backend_(backend), options_(options), cancel_(cancel), warnings_(warnings) {}

    json run(const Image& image, int page) {
        page_ = page;
        json out = {{"blank", false}, {"status", "complete"}, {"fallback", false}, {"termination", "stop"}, {"confidence", nullptr}, {"blocks", json::array()}};
        if (options_.task != Task::Block && is_uniform(image)) {
            out["blank"] = true;
            out["termination"] = "skipped";
            return out;
        }
        out["blank"] = is_blank(image);
        if (options_.task == Task::Layout) layout(image, out);
        else if (options_.task == Task::Block) block(image, out);
        else if (options_.block_mode) by_blocks(image, out);
        else ocr(image, out);
        if (!out["blocks"].empty()) out["blank"] = false;  // sparse, not empty
        return out;
    }

private:
    void warn(const char* code, const std::string& message) { warnings_.push_back({{"code", code}, {"page", page_}, {"message", message}}); }

    Result generate(const Image& source, Task task, int limit) {
        const Image image = scale_to_fit(source);
        GenerationOptions options;
        options.max_tokens = limit;
        for (int attempt = 0;; ++attempt) {
            cancel_.check();
            bool transport = false;
            try {
                auto result = backend_.generate(image, task, options, cancel_);
                if (attempt >= options_.retries || (result.finish != "repetition" && !has_repeat(result.text))) return result;
                warn("repetition_retry", std::string("The ") + task_name(task) + " output repeated itself and was generated again");
            } catch (const Error& e) {
                if (e.code() == "cancelled" || e.code() == "timeout" || attempt >= options_.retries || !e.details().value("transient", false)) throw;
                transport = true;
                warn("backend_retry", e.what());
            }
            if (transport) cancel_.sleep_ms(1500 * (attempt + 1));
            options.temperature = std::min(0.2 * (attempt + 1), 0.8);
            options.top_p = transport ? 0.1 : 0.95;
            options.seed = static_cast<std::uint32_t>(attempt + 1);
        }
    }

    int limit(int fallback) const { return options_.max_tokens > 0 ? options_.max_tokens : fallback; }

    static json make_block(const Image& image, const std::string& raw_label, const Box& box, int order) {
        const double w = image.width, h = image.height;
        const double x0 = round2(std::clamp(std::min(box.x0, box.x1) / 1000 * w, 0.0, w)), x1 = round2(std::clamp(std::max(box.x0, box.x1) / 1000 * w, 0.0, w));
        const double y0 = round2(std::clamp(std::min(box.y0, box.y1) / 1000 * h, 0.0, h)), y1 = round2(std::clamp(std::max(box.y0, box.y1) / 1000 * h, 0.0, h));
        return {{"id", order}, {"label", scrub_utf8(canonical_label(raw_label))}, {"raw_label", scrub_utf8(raw_label)}, {"reading_order", order},
                {"bbox", {x0, y0, x1, y1}}, {"polygon", {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}},
                {"text", ""}, {"html", ""}, {"confidence", nullptr}, {"skipped", false}, {"error", false}};
    }

    static Image crop_block(const Image& image, const json& block) {
        const auto& b = block["bbox"];
        return crop(image, static_cast<int>(b[0].get<double>()) - kCropPad, static_cast<int>(b[1].get<double>()) - kCropPad,
                    static_cast<int>(b[2].get<double>()) + kCropPad, static_cast<int>(b[3].get<double>()) + kCropPad);
    }

    static void set_html(json& block, const std::string& html) {
        block["html"] = scrub_utf8(html);
        block["text"] = html_to_text(block["html"].get<std::string>());
    }

    static void set_confidence(json& target, const Result& result) {
        if (result.confidence) target["confidence"] = std::round(*result.confidence * 1e4) / 1e4;
    }

    void ocr(const Image& image, json& out) {
        std::string reason;
        Result result;
        try {
            result = generate(image, Task::Ocr, limit(kOcrTokens));
        } catch (const Error& e) {
            // A dead transport cannot serve the fallback either.
            if (e.code() != "inference_failed") throw;
            reason = e.what();
        }
        std::vector<ParsedPageBlock> parsed;
        const bool blank = out["blank"].get<bool>();
        if (reason.empty()) {
            out["termination"] = result.finish;
            if (result.finish == "length") reason = "the output reached the token limit";
            else if (result.finish == "repetition" || detect_repeat(result.text)) reason = "the output repeated itself";
            else {
                parsed = parse_full_page(result.text);
                if (parsed.empty() && !blank) reason = "no block could be read from the output";
                else if (!parsed.empty() && parsed.back().truncated && result.finish != "stop") reason = "the output was cut off";
            }
        }
        if (!reason.empty()) {
            if (blank) {  // nothing to recover on an empty page
                warn("blank_page_output_ignored", "The page is blank and its output was ignored: " + reason);
                out["termination"] = "ignored";
                return;
            }
            warn("fallback_used", "Full-page recognition was replaced by block recognition: " + reason);
            out["fallback"] = true;
            by_blocks(image, out);
            return;
        }
        set_confidence(out, result);
        int order = 0;
        for (const auto& item : parsed) {
            auto block = make_block(image, item.label, item.bbox, order);
            const auto label = block["label"].get<std::string>();
            set_confidence(block, result);
            if (is_text_label(label) && is_blank(crop_block(image, block))) {
                warn("blank_block_dropped", "Text reported over an empty region was removed");
                continue;
            }
            if (is_skipped_label(label)) block["skipped"] = true;
            else set_html(block, item.html);
            if ((label == "Table" || label == "TableOfContents") && item.html.find("<table") == std::string::npos) recover_table(image, block);
            ++order;
            out["blocks"].push_back(std::move(block));
        }
    }

    void recover_table(const Image& image, json& block) {
        try {
            const auto result = generate(crop_block(image, block), Task::Block, block_token_budget(kTableCount, kBlockTokens));
            const auto html = clean_block_html(result.text);
            if (result.finish == "stop" && html.find("<table") != std::string::npos) {
                set_html(block, html);
                set_confidence(block, result);
                warn("table_recovered", "A table without structure was recognized again");
                return;
            }
        } catch (const Error& e) {
            if (e.code() != "inference_failed") throw;
        }
        warn("table_incomplete", "A table has no recoverable cell structure");
    }

    std::vector<ParsedLayoutBlock> detect(const Image& image, json& out) {
        const auto result = generate(image, Task::Layout, options_.task == Task::Layout ? limit(kLayoutTokens) : kLayoutTokens);
        out["termination"] = result.finish;
        if (result.finish == "length" || result.finish == "repetition")
            throw Error("inference_failed", "The layout output is incomplete", {{"stage", "layout"}, {"termination", result.finish}});
        set_confidence(out, result);
        auto items = parse_layout(result.text);
        if (items.empty() && !out["blank"].get<bool>())
            throw Error("inference_failed", "No block was found on the page", {{"stage", "layout"}});
        return items;
    }

    void layout(const Image& image, json& out) {
        int order = 0;
        for (const auto& item : detect(image, out)) {
            auto block = make_block(image, item.label, item.bbox, order);
            if (is_text_label(block["label"]) && is_blank(crop_block(image, block))) {
                warn("blank_block_dropped", "Text reported over an empty region was removed");
                continue;
            }
            ++order;
            block["confidence"] = out["confidence"];
            block["count"] = item.count;
            out["blocks"].push_back(std::move(block));
        }
    }

    void by_blocks(const Image& image, json& out) {
        const auto items = detect(image, out);
        int order = 0, failed = 0, attempted = 0;
        for (const auto& item : items) {
            auto block = make_block(image, item.label, item.bbox, order++);
            const auto label = block["label"].get<std::string>();
            if (is_skipped_label(label)) {
                block["skipped"] = true;
            } else if (is_text_label(label) && is_blank(crop_block(image, block))) {
                warn("blank_block_dropped", "Text reported over an empty region was removed");
                --order;
                continue;
            } else {
                ++attempted;
                try {
                    const auto result = generate(crop_block(image, block), Task::Block, block_token_budget(item.count, kBlockTokens));
                    set_html(block, clean_block_html(result.text));
                    set_confidence(block, result);
                    block["error"] = result.finish == "length" || result.finish == "repetition" || has_repeat(result.text);
                } catch (const Error& e) {
                    if (e.code() != "inference_failed") throw;
                    block["error"] = true;
                }
                if (block["error"].get<bool>()) {
                    ++failed;
                    warn("block_incomplete", "Block " + std::to_string(order - 1) + " could not be recognized completely");
                }
            }
            out["blocks"].push_back(std::move(block));
        }
        if (attempted && failed == attempted) throw Error("inference_failed", "No block on the page could be recognized", {{"stage", "block"}});
        if (failed) out["status"] = "partial";
        out["termination"] = failed ? "partial" : "stop";
    }

    void block(const Image& image, json& out) {
        Box box{0, 0, 1000, 1000};
        Image cropped;
        if (options_.region) {
            const auto& r = *options_.region;
            if (r.x0 >= image.width || r.y0 >= image.height)
                throw Error("invalid_request", "The region is outside the page", {{"field", "options.region"}, {"width", image.width}, {"height", image.height}});
            box = {r.x0 / image.width * 1000, r.y0 / image.height * 1000, r.x1 / image.width * 1000, r.y1 / image.height * 1000};
            cropped = crop(image, static_cast<int>(r.x0), static_cast<int>(r.y0), static_cast<int>(std::ceil(r.x1)), static_cast<int>(std::ceil(r.y1)));
        }
        const Image& source = options_.region ? cropped : image;
        if (is_uniform(source)) {
            out["blank"] = true;
            out["termination"] = "skipped";
            return;
        }
        const auto result = generate(source, Task::Block, limit(kBlockTokens));
        out["termination"] = result.finish;
        if (result.finish == "length" || result.finish == "repetition" || has_repeat(result.text))
            throw Error("inference_failed", "The block output is incomplete", {{"stage", "block"}, {"termination", result.finish}});
        auto item = make_block(image, "Block", box, 0);
        set_html(item, clean_block_html(result.text));
        set_confidence(item, result);
        set_confidence(out, result);
        if (!only_blank(result.text)) out["blocks"].push_back(std::move(item));
    }

    InferenceBackend& backend_;
    const ProcessOptions& options_;
    const CancelToken& cancel_;
    json& warnings_;
    int page_ = 0;
};

}  // namespace

std::vector<int> parse_pages(const std::string& selection, int page_count) {
    const auto fail = [&](const char* why) { return Error("invalid_request", why, {{"field", "options.pages"}, {"value", selection.substr(0, 100)}, {"page_count", page_count}}); };
    std::set<int> pages;
    if (selection.empty() || selection == "all") {
        for (int i = 0; i < page_count; ++i) pages.insert(i);
        return {pages.begin(), pages.end()};
    }
    std::size_t i = 0;
    const auto number = [&]() -> int {
        const auto start = i;
        while (i < selection.size() && selection[i] >= '0' && selection[i] <= '9') ++i;
        if (start == i || i - start > 6) throw fail("Pages must look like 1,3-5");
        return std::stoi(selection.substr(start, i - start));
    };
    for (;;) {
        const int first = number();
        int last = first;
        if (i < selection.size() && selection[i] == '-') { ++i; last = number(); }
        if (first < 1 || last < first) throw fail("Pages must look like 1,3-5");
        if (last > page_count) throw fail("The document has fewer pages than requested");
        for (int p = first; p <= last; ++p) pages.insert(p - 1);
        if (i == selection.size()) break;
        if (selection[i++] != ',') throw fail("Pages must look like 1,3-5");
    }
    return {pages.begin(), pages.end()};
}

json process_document(InferenceBackend& backend, const Bytes& data, const ProcessOptions& options, const Limits& limits,
                      const CancelToken& cancel, const ProgressCallback& progress) {
    const auto started = CancelToken::Clock::now();
    const auto since = [](CancelToken::Clock::time_point from) {
        return static_cast<std::int64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(CancelToken::Clock::now() - from).count());
    };
    if (data.empty()) throw Error("source_unreadable", "The document is empty");
    if (static_cast<std::int64_t>(data.size()) > limits.input_bytes)
        throw Error("source_too_large", "The document exceeds the configured limit", {{"bytes", data.size()}, {"limit", limits.input_bytes}});
    const auto kind = sniff(data);
    if (kind == FileKind::Unknown) throw Error("unsupported_input", "The document is not a PDF or a supported image");
    std::unique_ptr<PdfDocument> pdf;
    int available = 0;
    if (kind == FileKind::Pdf) {
        pdf = PdfDocument::open(data, options.password);
        available = pdf->page_count();
    } else {
        available = image_frame_count(data, kind);
    }
    if (available < 1) throw Error("source_unreadable", "The document has no pages");
    const auto selected = parse_pages(options.pages, available);
    if (static_cast<std::int64_t>(selected.size()) > limits.pdf_pages)
        throw Error("source_too_large", "The document has more pages than the configured limit", {{"pages", selected.size()}, {"limit", limits.pdf_pages}});

    json warnings = json::array(), pages = json::array();
    if (backend.model_name() == "fake") warnings.push_back({{"code", "fake_backend"}, {"message", "Results come from a test fixture, not from a model"}});
    std::string text;
    int failed = 0, partial = 0, done = 0;
    json first_error;
    std::int64_t budget = 0;
    if (progress) progress(0, static_cast<int>(selected.size()));
    for (const int index : selected) {
        cancel.check();
        const auto page_started = CancelToken::Clock::now();
        const int number = index + 1;
        json page = {{"page", number}, {"width", 0}, {"height", 0}, {"rotation", 0}};
        json body;
        try {
            Image image;
            if (pdf) {
                auto rendered = pdf->render(index, options.dpi, limits);
                page["rotation"] = rendered.rotation;
                page["dpi"] = round2(rendered.dpi);
                if (rendered.dpi < options.dpi - 0.01)
                    warnings.push_back({{"code", "dpi_reduced"}, {"page", number}, {"message", "The page is very large and was rendered at a lower resolution"}});
                image = std::move(rendered.image);
            } else {
                auto decoded = decode_image(data, kind, index, limits);
                page["rotation"] = decoded.rotation;
                image = std::move(decoded.image);
            }
            page["width"] = image.width;
            page["height"] = image.height;
            cancel.check();
            body = PageProcessor(backend, options, cancel, warnings).run(image, number);
        } catch (const Error& e) {
            // One unreadable or unrecognizable page does not discard the others.
            if (e.code() != "inference_failed" && e.code() != "source_unreadable" && e.code() != "source_too_large") throw;
            body = {{"blank", false}, {"status", "failed"}, {"fallback", false}, {"termination", "error"}, {"confidence", nullptr}, {"blocks", json::array()}, {"error", e.to_json()}};
            if (first_error.is_null()) first_error = e.to_json();
            ++failed;
            warnings.push_back({{"code", "page_failed"}, {"page", number}, {"message", e.what()}});
        }
        partial += body["status"] == "partial";
        page.update(body);
        page["timing_ms"] = since(page_started);
        std::string page_text;
        for (const auto& block : page["blocks"]) {
            const auto& t = block["text"].get_ref<const std::string&>();
            if (!t.empty()) page_text += (page_text.empty() ? "" : "\n\n") + t;
        }
        if (!page_text.empty()) text += (text.empty() ? "" : "\n\n") + page_text;
        budget += static_cast<std::int64_t>(page.dump().size());
        if (budget > limits.output_bytes) throw Error("source_too_large", "The result exceeds the configured output limit", {{"limit", limits.output_bytes}});
        pages.push_back(std::move(page));
        if (progress) progress(++done, static_cast<int>(selected.size()));
    }
    if (failed == static_cast<int>(selected.size()))
        throw Error(first_error["code"].get<std::string>(), first_error["message"].get<std::string>(),
                    selected.size() == 1 ? first_error["details"] : json{{"pages_failed", failed}, {"first", first_error}});
    return {{"schema", "surya.document"}, {"schema_version", "1.0"}, {"engine", "surya-4d"}, {"model", backend.model_name()}, {"task", task_name(options.task)},
            {"source", {{"format", kind_name(kind)}, {"page_count", available}}}, {"page_count", pages.size()}, {"complete", failed == 0 && partial == 0},
            {"pages", std::move(pages)}, {"text", text}, {"warnings", std::move(warnings)}, {"timing_ms", {{"total", since(started)}}}};
}

}  // namespace surya
