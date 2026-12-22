// Native unit tests: surya-tests GROUP TESTS_DIR
#include <cmath>
#include <algorithm>
#include <fstream>
#include <iostream>

#include <cpp-httplib/httplib.h>

#include "surya/args.hpp"
#include "surya/dom.hpp"
#include "surya/files.hpp"
#include "surya/http_client.hpp"
#include "surya/jobs.hpp"
#include "surya/manifest.hpp"
#include "surya/parser.hpp"
#include "surya/pdf.hpp"
#include "surya/render.hpp"
#include "surya/sanitize.hpp"
#include "surya/server.hpp"
#include "surya/sha256.hpp"

using namespace surya;
namespace fs = std::filesystem;

namespace {

int failures = 0;
std::string data_dir;

void report(bool ok, const char* file, int line, const std::string& what) {
    if (ok) return;
    ++failures;
    std::cerr << file << ":" << line << ": " << what << "\n";
}
#define CHECK(expr) report((expr), __FILE__, __LINE__, #expr)
#define EQUAL(a, b) do { const json x_ = (a), y_ = (b); report(x_ == y_, __FILE__, __LINE__, std::string(#a) + "\n  got  " + x_.dump() + "\n  want " + y_.dump()); } while (0)

template <typename Work>
std::string code_of(Work work) {
    try { work(); } catch (const Error& e) { return e.code(); } catch (const std::exception& e) { return std::string("std: ") + e.what(); }
    return "none";
}

struct TempDir {
    fs::path path = fs::temp_directory_path() / to_path(u8"surya tests ユニコード " + random_hex(6));
    TempDir() { fs::create_directories(path); }
    ~TempDir() { std::error_code ec; fs::remove_all(path, ec); }
    std::string file(const std::string& name) const { return from_path(path / to_path(name)); }
};

void put(const std::string& path, const std::string& data) { write_atomic(path, data, true); }
void put(const std::string& path, const Bytes& data) { put(path, std::string(data.begin(), data.end())); }

Image page_image(int width = 600, int height = 800) {  // white paper with black bars where text would be
    Image image;
    image.width = width;
    image.height = height;
    image.rgb.assign(static_cast<std::size_t>(width * height * 3), 255);
    for (int y = 40; y < height - 40; ++y)
        if (y / 8 % 3 == 0)
            for (int x = 40; x < width - 40; ++x)
                if (x % 5 < 3) for (int c = 0; c < 3; ++c) image.rgb[static_cast<std::size_t>((y * width + x) * 3 + c)] = 0;
    return image;
}

class Script : public InferenceBackend {
public:
    struct Step { Task task; std::string text; std::string finish = "stop"; std::string error; bool transient = false; int delay = 0; };
    std::vector<Step> steps;
    std::vector<GenerationOptions> seen;
    std::vector<std::string> tasks;
    explicit Script(std::vector<Step> s) : steps(std::move(s)) {}
    std::string model_name() const override { return "script"; }
    json info() const override { return json::object(); }
    Result generate(const Image& image, Task task, const GenerationOptions& options, const CancelToken& cancel) override {
        CHECK(image.width % 28 == 0 && image.height % 28 == 0);
        seen.push_back(options);
        tasks.push_back(task_name(task));
        for (auto it = steps.begin(); it != steps.end(); ++it) {
            if (it->task != task) continue;
            const auto step = *it;
            if (std::count_if(steps.begin(), steps.end(), [&](const Step& s) { return s.task == task; }) > 1) steps.erase(it);
            cancel.sleep_ms(step.delay);
            if (!step.error.empty()) throw Error(step.error, "scripted", {{"transient", step.transient}});
            return {step.text, 5, 0.5, step.finish};
        }
        throw Error("inference_failed", "script exhausted");
    }
};

const std::string kGood = "<|Section-Header|><|60|><|40|><|900|><|100|><h2>Title</h2><|Text|><|60|><|120|><|900|><|900|><p>Body</p><|Picture|><|60|><|120|><|900|><|900|><img alt=\"x\"/>";

json run_doc(InferenceBackend& backend, const ProcessOptions& options = {}, const Image& image = page_image()) {
    CancelToken cancel;
    return process_document(backend, encode_png(image), options, Limits{}, cancel);
}

bool has_warning(const json& doc, const std::string& code) {
    return std::any_of(doc["warnings"].begin(), doc["warnings"].end(), [&](const json& w) { return w["code"] == code; });
}

// ---------------------------------------------------------------- parser

void test_parser() {
    EQUAL(sanitize_html("<p onclick=\"x()\">a<script>alert(1)</script></p>"), "<p>a</p>");
    EQUAL(sanitize_html("<a href=\"javascript:alert(1)\">x</a>"), "<a>x</a>");
    EQUAL(sanitize_html("<a href=\" java\nscript:alert(1)\">x</a>"), "<a>x</a>");
    EQUAL(sanitize_html("<a href=\"&#106;avascript:alert(1)\">x</a>"), "<a>x</a>");
    EQUAL(sanitize_html("<iframe src=\"https://x\"></iframe><style>p{}</style>ok"), "ok");
    CHECK(sanitize_html("<img src=\"http://x/y.png\" onerror=\"a\" alt=\"logo\">").find("onerror") == std::string::npos);
    CHECK(sanitize_html("<img src=\"http://x/y.png\" alt=\"logo\">").find("http") == std::string::npos);
    CHECK(sanitize_html("<svg><script>1</script></svg>").find("script") == std::string::npos);
    CHECK(sanitize_html("<td colspan=\"2\" style=\"x\">a</td>").find("style") == std::string::npos);
    CHECK(sanitize_html("<p style=\"background:url(x)\">a</p>").find("url") == std::string::npos);
    // Sanitizing is stable: a second pass changes nothing.
    for (const std::string s : {"<p>a & b < c</p>", "<<b>x</b>", "<math><script>1</script>x</math>", "<table><tr><td>1<td>2</table>", "&lt;script&gt;", "<p title=\"&quot;&gt;\">q</p>"}) {
        const auto once = sanitize_html(s);
        EQUAL(sanitize_html(once), once);
    }
    std::string deep;
    for (int i = 0; i < 20000; ++i) deep += "<div><b>";
    CHECK(sanitize_html(deep).size() < deep.size() * 3);  // no stack overflow
    CHECK(parse_full_page("<|Text|><|1|><|2|><|3|><|4|>" + deep).size() == 1);

    EQUAL(strip_end_marker("abc <|im_end|>\n"), "abc");
    EQUAL(strip_end_marker("abc "), "abc ");
    EQUAL(block_token_budget(0, 8192), 100);
    EQUAL(block_token_budget(9000, 8192), 8192);
    EQUAL(canonical_label("Section-Header"), "SectionHeader");
    EQUAL(canonical_label("New-Label"), "New-Label");
    CHECK(in_repeat_loop(std::string(4000, '.')));
    CHECK(!in_repeat_loop(std::string(2000, '.')));
    EQUAL(code_of([] { parse_layout("no json"); }), "inference_failed");

    EQUAL(html_to_text("<h1>T</h1><p>a <b>b</b></p><ul><li>x</li><li>y</li></ul>"), "T\na b\nx\ny");
    EQUAL(html_to_text("<table><tr><th>a</th><th>b</th></tr><tr><td>1</td><td>2</td></tr></table>"), "a\tb\n1\t2");
    EQUAL(html_to_markdown("<h2>T</h2><p>a <b>b</b> <i>c</i></p>"), "## T\n\na **b** *c*");
    EQUAL(html_to_markdown("<table><tr><th>a|b</th><th>c</th></tr><tr><td>1</td><td></td></tr></table>"), "| a\\|b | c |\n| --- | --- |\n| 1 |  |");
    CHECK(html_to_markdown("<table><tr><td colspan=\"2\">a</td></tr></table>").rfind("<table>", 0) == 0);
    EQUAL(html_to_markdown("<ol><li>x<ul><li>y</li></ul></li><li>z</li></ol>"), "1. x\n   - y\n2. z");
    EQUAL(html_to_markdown("<ul><li>• a</li><li>・b</li><li>c • d</li></ul>"), "- a\n- b\n- c • d");
    EQUAL(html_to_markdown("<p>E = <math>mc^2</math></p>"), "E = $mc^2$");
    CHECK(!valid_utf8("\xC0\x80") && !valid_utf8("\xED\xA0\x80") && valid_utf8(u8"日本語"));
    EQUAL(scrub_utf8("a\xFF"), u8"a\uFFFD");
}

// ---------------------------------------------------------------- golden

std::uint32_t rolling(const Image& image) {
    std::uint32_t h = 0;
    for (auto b : image.rgb) h = h * 31 + b;
    return h;
}

// BeautifulSoup sorts attributes and shortens whitespace-only text when it
// serializes; neither changes what the HTML means.
std::string canonical(const std::string& html) {
    auto root = dom::parse(html);
    dom::walk(*root, [](dom::Node& n) {
        std::sort(n.attrs.begin(), n.attrs.end());
    });
    std::string out;
    for (const char c : dom::serialize_children(*root)) {
        const bool blank = c == ' ' || (c >= '\t' && c <= '\r');
        if (!blank) out += c;
        else if (out.empty() || out.back() != ' ') out += ' ';
    }
    return out;
}

void run_golden(const std::string& path) {
    std::ifstream in(to_path(path), std::ios::binary);
    CHECK(in.good());
    std::string line;
    int number = 0, cases = 0;
    const auto same = [&](const char* what, const json& got, const json& want, const json& input) {
        ++cases;
        if (got == want) return;
        if (++failures <= 25) std::cerr << "golden line " << number << " " << what << "\n  in   " << input.dump() << "\n  got  " << got.dump() << "\n  want " << want.dump() << "\n";
    };
    while (std::getline(in, line)) {
        ++number;
        const auto c = json::parse(line);
        const auto kind = c["kind"].get<std::string>();
        if (kind == "text") {
            const auto text = c["text"].get<std::string>();
            same("compact", decode_compact(text), c["compact"], c["text"]);
            if (c["merged"].is_string()) same("merged", canonical(convert_merged_cells(text)), canonical(c["merged"].get<std::string>()), c["text"]);
            if (c["page"].is_array()) {
                // Upstream leaves sanitizing to its caller: apply ours to its HTML before comparing.
                json got = json::array(), want = c["page"];
                for (const auto& b : parse_full_page(text)) got.push_back({{"label", b.label}, {"bbox", {b.bbox.x0, b.bbox.y0, b.bbox.x1, b.bbox.y1}}, {"html", canonical(b.html)}, {"truncated", b.truncated}});
                for (auto& b : want) b["html"] = canonical(sanitize_html(b["html"].get<std::string>()));
                same("page", got, want, c["text"]);
            }
            if (c["block"].is_string()) same("block", html_to_text(clean_block_html(text)), html_to_text(sanitize_html(c["block"].get<std::string>())), c["text"]);
        } else if (kind == "layout") {
            json got = json::array();
            try {
                for (const auto& b : parse_layout(c["text"].get<std::string>())) got.push_back({{"label", b.label}, {"bbox", {b.bbox.x0, b.bbox.y0, b.bbox.x1, b.bbox.y1}}, {"count", b.count}});
            } catch (const Error&) { got = {{"raises", true}}; }
            same("layout", got, c["blocks"], c["text"]);
        } else if (kind == "repeat") {
            same("repeat", detect_repeat(c["text"].get<std::string>()), c["whole"], c["text"]);
            same("repeat cut", detect_repeat(c["text"].get<std::string>(), 50), c["cut"], c["text"]);
        } else if (kind == "size") {
            int w = 0, h = 0;
            surya_size(c["size"][0], c["size"][1], w, h);
            same("size", {w, h}, c["fitted"], c["size"]);
        } else if (kind == "resize") {
            Image image;
            image.width = c["size"][0];
            image.height = c["size"][1];
            std::uint32_t x = c["seed"];
            for (int i = 0; i < image.width * image.height * 3; ++i) { x = (x * 1103515245u + 12345u) & 0x7FFFFFFFu; image.rgb.push_back(static_cast<std::uint8_t>(x >> 16)); }
            const auto fitted = scale_to_fit(image);
            same("resize size", {fitted.width, fitted.height}, c["fitted"], c["size"]);
            same("resize pixels", rolling(fitted), c["hash"], c["size"]);
        } else if (kind == "blank") {
            Image image;
            image.width = 100;
            image.height = 80;
            for (int i = 0; i < 8000; ++i) for (int k = 0; k < 3; ++k) image.rgb.push_back(c["color"][static_cast<std::size_t>(k)]);
            for (int i = 0; i < c["dots"]; ++i) for (int k = 0; k < 3; ++k) image.rgb[static_cast<std::size_t>((i * 3 % 80 * 100 + i * 7 % 100) * 3 + k)] = 0;
            same("blank", is_blank(image), c["blank"], c["color"]);
        }
    }
    std::cout << cases << " golden comparisons, " << failures << " mismatches\n";
    CHECK(cases > 100);
}

// ---------------------------------------------------------------- image

void test_image() {
    const auto image = page_image(301, 203);
    const auto png = encode_png(image);
    CHECK(sniff(png) == FileKind::Png);
    CHECK(decode_image(png, FileKind::Png, 0, Limits{}).image.rgb == image.rgb);
    Image noise = image;
    std::uint32_t x = 7;
    for (auto& b : noise.rgb) { x = x * 1664525 + 1013904223; b = static_cast<std::uint8_t>(x >> 24); }
    CHECK(decode_image(encode_png(noise), FileKind::Png, 0, Limits{}).image.rgb == noise.rgb);
    CHECK(encode_png(page_image(1654, 2339)).size() < 1500000);
    // A 2x1 image through all eight EXIF orientations.
    Image pair;
    pair.width = 2;
    pair.height = 1;
    pair.rgb = {1, 1, 1, 2, 2, 2};
    EQUAL(apply_orientation(pair, 3).image.rgb[0], 2);
    const auto turned = apply_orientation(pair, 6);
    EQUAL(json({turned.image.width, turned.image.height, turned.rotation, turned.image.rgb[0]}), json({1, 2, 90, 1}));
    const auto back = apply_orientation(pair, 8);
    EQUAL(json({back.rotation, back.image.rgb[0]}), json({270, 2}));
    for (int o = 0; o < 10; ++o) EQUAL(apply_orientation(pair, o).image.rgb.size(), 6);
    Limits small;
    small.image_side = 300;
    EQUAL(code_of([&] { decode_image(png, FileKind::Png, 0, small); }), "source_too_large");
    small = Limits{};
    small.image_bytes = 1000;
    EQUAL(code_of([&] { decode_image(png, FileKind::Png, 0, small); }), "source_too_large");
    for (std::size_t cut : {std::size_t{9}, std::size_t{30}, png.size() / 2}) {
        const Bytes broken(png.begin(), png.begin() + static_cast<long>(cut));
        EQUAL(code_of([&] { decode_image(broken, FileKind::Png, 0, Limits{}); }), "source_unreadable");
    }
    EQUAL(base64({'a', 'b'}), "YWI=");
    CHECK(is_uniform(Image{1, 1, {9, 9, 9}}));
    CHECK(!is_uniform(image));
    const auto part = crop(image, -5, -5, 10, 10);
    EQUAL(json({part.width, part.height}), json({10, 10}));
    EQUAL(crop(image, 50, 50, 40, 40).width, 1);
    if (PdfDocument::available()) {
        const auto read = [&](const char* name) { return read_source(data_dir + "/data/" + name, 1 << 24); };
        const auto tiff = read("two-pages.tiff");
        CHECK(sniff(tiff) == FileKind::Tiff);
        EQUAL(image_frame_count(tiff, FileKind::Tiff), 2);
        const auto second = decode_image(tiff, FileKind::Tiff, 1, Limits{});
        EQUAL(json({second.image.width, second.image.height}), json({40, 30}));
        CHECK(second.image.rgb[0] < 10 && second.image.rgb[2] > 245);  // blue frame
        EQUAL(code_of([&] { decode_image(tiff, FileKind::Tiff, 0, small); }), "source_too_large");
        const auto rotated = decode_image(read("rotated.jpg"), FileKind::Jpeg, 0, Limits{});
        EQUAL(json({rotated.image.width, rotated.image.height, rotated.rotation}), json({30, 60, 90}));
    }
}

// ---------------------------------------------------------------- document

void test_document() {
    {
        Script s({{Task::Ocr, kGood}});
        const auto d = run_doc(s);
        EQUAL(d["schema"], "surya.document");
        EQUAL(d["complete"], true);
        const auto& p = d["pages"][0];
        EQUAL(p["blocks"].size(), 3);
        EQUAL(p["blocks"][0]["label"], "SectionHeader");
        EQUAL(p["blocks"][0]["raw_label"], "Section-Header");
        EQUAL(p["blocks"][0]["bbox"], json({36.0, 32.0, 540.0, 80.0}));
        EQUAL(p["blocks"][2]["skipped"], true);
        EQUAL(p["blocks"][2]["html"], "");
        EQUAL(d["text"], "Title\n\nBody");
        EQUAL(s.seen.size(), 1);
        EQUAL(s.seen[0].temperature, 0.0);
        EQUAL(s.seen[0].max_tokens, 12288);
        for (const char* format : {"text", "html", "markdown"}) CHECK(render_document(d, format).find("Title") != std::string::npos);
    }
    {  // truncated page -> layout and blocks
        Script s({{Task::Ocr, kGood, "length"}, {Task::Layout, R"([{"label":"Text","bbox":"60 40 900 900","count":20},{"label":"Image","bbox":"60 40 900 900","count":0}])"}, {Task::Block, "<p>Recovered</p>"}});
        const auto d = run_doc(s);
        EQUAL(d["pages"][0]["fallback"], true);
        EQUAL(d["complete"], true);
        EQUAL(d["text"], "Recovered");
        EQUAL(d["pages"][0]["blocks"][1]["skipped"], true);
        EQUAL(s.seen.back().max_tokens, 120);
        CHECK(has_warning(d, "fallback_used"));
    }
    {  // a truncated block is never complete
        Script s({{Task::Ocr, "garbage"}, {Task::Layout, R"([{"label":"Text","bbox":"60 40 900 900"},{"label":"Text","bbox":"60 40 900 900"}])"}, {Task::Block, "<p>ok</p>"}, {Task::Block, "<p>cut", "length"}});
        const auto d = run_doc(s);
        EQUAL(d["complete"], false);
        EQUAL(d["pages"][0]["status"], "partial");
        EQUAL(d["pages"][0]["blocks"][1]["error"], true);
    }
    {  // repetition escalates temperature, then falls back
        std::string loop = "<|Text|><|60|><|40|><|900|><|900|><p>";
        for (int i = 0; i < 40; ++i) loop += "again and ";
        Script s({{Task::Ocr, loop}, {Task::Layout, R"([{"label":"Text","bbox":"60 40 900 900"}])"}, {Task::Block, "<p>ok</p>"}});
        const auto d = run_doc(s);
        EQUAL(std::count(s.tasks.begin(), s.tasks.end(), "ocr"), 4);
        CHECK(s.seen[1].temperature > 0.19 && s.seen[3].temperature < 0.61 && s.seen[1].top_p > 0.9);
        EQUAL(d["pages"][0]["fallback"], true);
    }
    {  // transient transport failures are retried, permanent ones are not
        Script s({{Task::Ocr, "", "stop", "backend_unavailable", true}, {Task::Ocr, kGood}});
        CHECK(has_warning(run_doc(s), "backend_retry"));
        Script dead({{Task::Ocr, "", "stop", "backend_unavailable"}});
        EQUAL(code_of([&] { run_doc(dead); }), "backend_unavailable");
        EQUAL(dead.seen.size(), 1);
    }
    {  // blank page: no inference at all
        Script s({});
        Image white = page_image();
        std::fill(white.rgb.begin(), white.rgb.end(), std::uint8_t{255});
        const auto d = run_doc(s, {}, white);
        EQUAL(d["pages"][0]["blank"], true);
        EQUAL(d["pages"][0]["blocks"].size(), 0);
        EQUAL(s.seen.size(), 0);
    }
    {  // text reported over empty margins is dropped
        Script s({{Task::Ocr, kGood + "<|Text|><|0|><|960|><|900|><|990|><p>ghost</p>"}});
        const auto d = run_doc(s);
        CHECK(d["text"].get<std::string>().find("ghost") == std::string::npos);
        CHECK(has_warning(d, "blank_block_dropped"));
    }
    {  // table without cells is recognized again
        Script s({{Task::Ocr, "<|Table|><|60|><|40|><|900|><|900|>a b c"}, {Task::Block, "<table><tr><td>a</td></tr></table>"}});
        const auto d = run_doc(s);
        CHECK(has_warning(d, "table_recovered"));
        CHECK(d["pages"][0]["blocks"][0]["html"].get<std::string>().rfind("<table>", 0) == 0);
    }
    {  // unknown labels survive
        Script s({{Task::Ocr, "<div data-label=\"New-Thing\" data-bbox=\"60 40 900 900\"><p>x</p></div>"}});
        EQUAL(run_doc(s)["pages"][0]["blocks"][0]["label"], "New-Thing");
    }
    {  // layout and block tasks
        Script s({{Task::Layout, R"([{"label":"Table","bbox":"0 0 1000 1000","count":9}])"}, {Task::Block, "<p>part</p>"}});
        ProcessOptions o;
        o.task = Task::Layout;
        EQUAL(run_doc(s, o)["pages"][0]["blocks"][0]["count"], 9);
        o.task = Task::Block;
        o.region = Box{60, 80, 300, 400};
        EQUAL(run_doc(s, o)["pages"][0]["blocks"][0]["bbox"], json({60.0, 80.0, 300.0, 400.0}));
        o.region = Box{6000, 80, 6300, 400};
        EQUAL(code_of([&] { run_doc(s, o); }), "invalid_request");
    }
    {  // deadline and cancellation fail the whole document
        Script s({{Task::Ocr, kGood, "stop", "", false, 5000}});
        CancelToken cancel;
        cancel.set_timeout_ms(60);
        EQUAL(code_of([&] { process_document(s, encode_png(page_image()), {}, Limits{}, cancel); }), "timeout");
        CancelToken stopped;
        std::thread stopper([&] { std::this_thread::sleep_for(std::chrono::milliseconds(40)); stopped.cancel(); });
        EQUAL(code_of([&] { process_document(s, encode_png(page_image()), {}, Limits{}, stopped); }), "cancelled");
        stopper.join();
    }
    EQUAL(json(parse_pages("3,1-2,2", 5)), json({0, 1, 2}));
    EQUAL(parse_pages("", 3).size(), 3);
    for (const char* bad : {"0", "2-1", "9", "a", "1,", "1-", "-1", "1 2", "9999999999"}) EQUAL(code_of([&] { parse_pages(bad, 5); }), "invalid_request");
    CancelToken cancel;
    Script s({{Task::Ocr, kGood}});
    EQUAL(code_of([&] { process_document(s, {'x', 'y'}, {}, Limits{}, cancel); }), "unsupported_input");
    EQUAL(code_of([&] { process_document(s, {}, {}, Limits{}, cancel); }), "source_unreadable");
    {  // float noise in the page size adds no pixel, a real fraction does
        const double noisy = static_cast<double>(std::nextafter(533.33333F, 600.0F)) * 0.75;
        CHECK(noisy > 400);
        EQUAL(pdf_pixels(noisy, 200, 72, Limits{}).width, 400);
        EQUAL(pdf_pixels(noisy, 200, 1200, Limits{}).width, 6667);
        EQUAL(pdf_pixels(400.1, 200, 72, Limits{}).width, 401);
    }
    if (PdfDocument::available()) {
        const auto read = [&](const char* name) { return read_source(data_dir + "/data/" + name, 1 << 24); };
        ProcessOptions o;
        o.dpi = 72;
        const auto rotated = process_document(s, read("rotated.pdf"), o, Limits{}, cancel);
        EQUAL(rotated["page_count"], 4);
        for (int i = 0; i < 4; ++i) {
            const auto& p = rotated["pages"][static_cast<std::size_t>(i)];
            EQUAL(p["rotation"], i * 90);
            EQUAL(p["width"], i % 2 ? 200 : 400);
            EQUAL(p["height"], i % 2 ? 400 : 200);
        }
        o.dpi = 720;  // the platform must report the exact page size, not one rounded to its own unit
        o.pages = "1";
        const auto fine = process_document(s, read("rotated.pdf"), o, Limits{}, cancel);
        EQUAL(fine["pages"][0]["width"], 4000);
        EQUAL(fine["pages"][0]["height"], 2000);
        o.dpi = 72;
        o.pages = "";
        // The black mark sits in the page's own top-left corner: rotation moves it clockwise.
        auto pdf = PdfDocument::open(read("rotated.pdf"), "");
        const auto dark = [&](int page, bool right, bool bottom) {
            const auto image = pdf->render(page, 72, Limits{}).image;
            const int px = right ? image.width - 15 : 15, py = bottom ? image.height - 15 : 15;
            return image.rgb[static_cast<std::size_t>((py * image.width + px) * 3)] < 128;
        };
        CHECK(dark(0, false, false) && dark(1, true, false) && dark(2, true, true) && dark(3, false, true));
        o.pages = "2";
        EQUAL(process_document(s, read("rotated.pdf"), o, Limits{}, cancel)["pages"][0]["page"], 2);
        o.pages = "";
        Limits one;
        one.pdf_pages = 1;
        EQUAL(code_of([&] { process_document(s, read("rotated.pdf"), o, one, cancel); }), "source_too_large");
        EQUAL(code_of([&] { process_document(s, read("encrypted.pdf"), o, Limits{}, cancel); }), "source_unreadable");
        o.password = "wrong";
        EQUAL(code_of([&] { process_document(s, read("encrypted.pdf"), o, Limits{}, cancel); }), "source_unreadable");
        o.password = "user";
        EQUAL(process_document(s, read("encrypted.pdf"), o, Limits{}, cancel)["page_count"], 1);
        o.dpi = 1200;
        Limits side;
        side.image_side = 1000;
        const auto reduced = process_document(s, read("encrypted.pdf"), o, side, cancel);
        EQUAL(std::max(reduced["pages"][0]["width"], reduced["pages"][0]["height"]), 1000);
        CHECK(has_warning(reduced, "dpi_reduced"));
        EQUAL(code_of([&] { PdfDocument::open({'%', 'P', 'D', 'F', '-', '1'}, ""); }), "source_unreadable");
    }
}

// ---------------------------------------------------------------- protocol

void test_protocol() {
    const auto field = [](const std::string& text) -> json {
        try { parse_request_text(text); } catch (const Error& e) { return e.details().value("field", json()); }
        return "accepted";
    };
    EQUAL(field(R"({"protocol":1,"source":{"path":"a"}})"), "accepted");
    EQUAL(field(R"({"protocol":1.0,"source":{"path":"a"},"options":{"dpi":192.0,"retries":0}})"), "accepted");
    EQUAL(field(R"({"source":{"path":"a"}})"), "protocol");
    EQUAL(field(R"({"protocol":"1","source":{"path":"a"}})"), "protocol");
    EQUAL(field(R"({"protocol":1,"source":{"path":"a"},"backend":"http"})"), "backend");
    EQUAL(field(R"({"protocol":1,"source":{"path":"a","url":"x"}})"), "source.url");
    EQUAL(field(R"({"protocol":1})"), "source.path");
    EQUAL(field(R"({"protocol":1,"id":7,"source":{"path":"a"}})"), "id");
    EQUAL(field(R"({"protocol":1,"source":{"path":"a"},"options":{"dpi":10}})"), "options.dpi");
    EQUAL(field(R"({"protocol":1,"source":{"path":"a"},"options":{"timeout_ms":1.5}})"), "options.timeout_ms");
    EQUAL(field(R"({"protocol":1,"source":{"path":"a"},"options":{"inference_url":"http://x"}})"), "options.inference_url");
    EQUAL(field(R"({"protocol":1,"source":{"path":"a"},"options":{"region":[1,2,3]}})"), "options.region");
    EQUAL(field(R"({"protocol":1,"task":"block","source":{"path":"a"},"options":{"region":[5,2,3,4]}})"), "options.region");
    EQUAL(field("{\"protocol\":1,\"source\":{\"path\":\"a\\u0000b\"}}"), "source.path");
    EQUAL(field("{nope"), "");
    EQUAL(code_of([] { parse_request_text(R"({"protocol":1,"task":"table","source":{"path":"a"}})"); }), "unsupported_task");
    EQUAL(code_of([] { parse_request_text(R"({"protocol":1,"source":{"path":"a"},"output":{"format":"docx"}})"); }), "unsupported_format");

    const auto args = [](std::vector<std::string> v) { return code_of([&] { parse_arguments(v); }); };
    EQUAL(args({"--version"}), "none");
    EQUAL(args({"--input", "a", "--dpi", "300", "--format=markdown"}), "none");
    EQUAL(args({"--serve", "--http", "127.0.0.1:0"}), "none");
    EQUAL(args({"model", "fetch", "surya-2.5-q8", "--accept-license"}), "none");
    for (const std::vector<std::string>& bad : std::vector<std::vector<std::string>>{
             {"--dpi", "300"}, {"--input"}, {"--input", "a", "--dpi", "x"}, {"--input", "a", "--dpi", "5"}, {"--input", "a", "--bogus"}, {"a.png"}, {"--serve"},
             {"--serve", "--stdio", "--http", "a:1"}, {"--stdio"}, {"--input", "a", "--input", "b"}, {"--version", "--help"}, {"--version=1"}, {"model"}, {"model", "delete"},
             {"--request", "r", "--dpi", "100"}, {"--serve", "--http", "nope"}, {"--input", "a", "--token-env", "X"}})
        EQUAL(args(bad), "invalid_options");
    EQUAL(args({"--input", "a", "--region", "1,2,3,4"}), "invalid_request");
    CHECK(usage().find("--inference-url") != std::string::npos);

    EQUAL(parse_url("http://LOCALHOST:80/x").loopback, true);
    EQUAL(parse_url("http://127.0.0.1.evil.com/").loopback, false);
    EQUAL(parse_url("http://[::1]:9/").port, 9);
    for (const char* bad : {"ftp://x", "http://u:p@h/", "http://", "http://h:0/", "http://h:99999/", "http://h/#f", "http://a b/", "h"}) EQUAL(code_of([&] { parse_url(bad); }), "invalid_options");
    BackendConfig remote;
    remote.backend = "http";
    remote.inference_url = "http://example.com";
    remote.api_key_env = "KEY";
    EQUAL(code_of([&] { validate_backend_config(remote); }), "invalid_options");
    remote.inference_url = "https://example.com";
    EQUAL(code_of([&] { validate_backend_config(remote); }), "none");

    TempDir temp;
    const auto file = temp.file(u8"結果 'x'.json");
    write_atomic(file, "one", false);
    EQUAL(code_of([&] { write_atomic(file, "two", false); }), "invalid_request");
    write_atomic(file, "two", true);
    EQUAL(read_text(file, 100, "f"), "two");
    EQUAL(code_of([&] { read_text(file, 1, "f"); }), "source_too_large");
    EQUAL(code_of([&] { read_text(temp.file("none"), 1, "f"); }), "source_not_found");
    EQUAL(std::distance(fs::directory_iterator(temp.path), fs::directory_iterator{}), 1);
}

// ---------------------------------------------------------------- jobs

Request request_for(const std::string& path, const std::string& id) {
    return parse_request({{"protocol", 1}, {"id", id}, {"source", {{"path", path}}}});
}

void test_jobs() {
    TempDir temp;
    const auto source = temp.file("page.png");
    put(source, encode_png(page_image()));
    Script slow({{Task::Ocr, kGood, "stop", "", false, 150}});
    std::vector<std::string> order;
    std::mutex mutex;
    {
        JobManager jobs(slow, Limits{}, 3);
        const auto note = [&](const json& e) { const std::lock_guard<std::mutex> lock(mutex); order.push_back(e["id"].get<std::string>() + (e["ok"].get<bool>() ? "+" : "-")); };
        const auto a = jobs.submit(request_for(source, "a"), note);
        const auto b = jobs.submit(request_for(source, "b"), note);
        const auto c = jobs.submit(request_for(source, "c"), note);
        EQUAL(code_of([&] { jobs.submit(request_for(source, "d")); }), "busy");
        CHECK(jobs.cancel(b));
        CHECK(!jobs.cancel(b));
        EQUAL(jobs.status(b, 0)["status"], "cancelled");
        EQUAL(jobs.status(a, 5000)["status"], "succeeded");
        EQUAL(jobs.status(a, 0)["progress"], json({{"done", 1}, {"total", 1}}));
        EQUAL(jobs.status(c, 5000)["response"]["value"]["text"], "Title\n\nBody");
        EQUAL(code_of([&] { jobs.status("nope", 0); }), "invalid_request");
        const auto running = jobs.submit(request_for(source, "e"), note);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        CHECK(jobs.cancel_request("e"));
        EQUAL(jobs.status(running, 5000)["response"]["error"]["code"], "cancelled");
        jobs.submit(request_for(temp.file("missing"), "f"), note);
        jobs.submit(request_for(source, "g"), note);
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        jobs.shutdown(0);
        EQUAL(code_of([&] { jobs.submit(request_for(source, "h")); }), "busy");
    }
    EQUAL(json(order), json({"b-", "a+", "c+", "e-", "f-", "g-"}));  // every job reported exactly once
}

// ---------------------------------------------------------------- manifest

void test_manifest() {
    Sha256 h;
    h.update("abc", 3);
    EQUAL(h.hex(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    Sha256 million;
    for (int i = 0; i < 1000; ++i) million.update(std::string(1000, 'a').data(), 1000);
    EQUAL(million.hex(), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

    TempDir temp;
    const ModelStore builtin("", temp.file("models"));
    EQUAL(builtin.default_id(), "surya-2.5-q8");
    EQUAL(builtin.list()["models"].size(), 2);
    EQUAL(builtin.list()["models"][0]["installed"], false);
    CancelToken cancel;
    EQUAL(code_of([&] { builtin.verify("surya-2.5-q8", cancel); }), "model_missing");
    EQUAL(code_of([&] { builtin.verify("unknown", cancel); }), "model_missing");
    EQUAL(code_of([&] { builtin.fetch("surya-2.5-q8", false, false, cancel, {}); }), "invalid_options");

    const std::string hash = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    json manifest = {{"schema", 1}, {"default", "m"}, {"models", {{{"id", "m"}, {"repository", "o/r"}, {"revision", std::string(40, 'a')}, {"ctx_size", 8192},
        {"files", {{{"name", "a.gguf"}, {"role", "model"}, {"size", 3}, {"sha256", hash}}, {{"name", "b.gguf"}, {"role", "vision_projector"}, {"size", 3}, {"sha256", hash}}}}}}}};
    const auto path = temp.file("m.json");
    put(path, manifest.dump());
    const ModelStore store(path, temp.file("models"));
    fs::create_directories(temp.path / "models" / "m");
    put(temp.file("models/m/a.gguf"), std::string("abc"));
    put(temp.file("models/m/b.gguf"), std::string("abc"));
    EQUAL(store.verify("m", cancel)["verified"], true);
    BackendConfig config;
    EQUAL(store.resolve(config, cancel).ctx_size, 8192);
    put(temp.file("models/m/b.gguf"), std::string("abd"));  // same size, changed content
    fs::last_write_time(temp.path / "models" / "m" / "b.gguf", fs::file_time_type::clock::now() + std::chrono::hours(1));
    EQUAL(code_of([&] { store.resolve(config, cancel); }), "model_mismatch");
    put(temp.file("models/m/b.gguf"), std::string("ab"));
    EQUAL(code_of([&] { store.verify("m", cancel); }), "model_mismatch");
    EQUAL(code_of([&] { store.fetch("m", true, false, cancel, {}); }), "model_mismatch");  // never replaces silently
    const auto rejects = [&](const std::function<void(json&)>& change) {
        auto broken = manifest;
        change(broken);
        put(path, broken.dump());
        return code_of([&] { ModelStore(path, "x"); });
    };
    EQUAL(rejects([](json& m) { m["models"][0]["files"][0]["name"] = "../a"; }), "model_mismatch");
    EQUAL(rejects([](json& m) { m["models"][0]["id"] = ".."; }), "model_mismatch");
    EQUAL(rejects([](json& m) { m["models"][0]["repository"] = "https://evil/x"; }), "model_mismatch");
    EQUAL(rejects([](json& m) { m["models"][0]["revision"] = "main"; }), "model_mismatch");
    EQUAL(rejects([](json& m) { m["models"][0]["files"][0]["sha256"] = "PINNED"; }), "model_mismatch");
    EQUAL(rejects([](json& m) { m["default"] = "z"; }), "model_mismatch");
    config.model = temp.file("models/m/a.gguf");
    EQUAL(code_of([&] { store.resolve(config, cancel); }), "invalid_options");
    config.mmproj = temp.file("models/m/b.gguf");
    EQUAL(code_of([&] { store.resolve(config, cancel); }), "model_mismatch");  // not GGUF
    config.model = temp.file("none.gguf");
    EQUAL(code_of([&] { store.resolve(config, cancel); }), "model_missing");
}

// ---------------------------------------------------------------- http

void test_http() {
    // A stand-in inference server.
    httplib::Server fake;
    std::atomic<int> calls{0};
    std::string authorization;
    json last;
    fake.Post("/v1/chat/completions", [&](const httplib::Request& q, httplib::Response& r) {
        const int n = ++calls;
        authorization = q.get_header_value("Authorization");
        last = json::parse(q.body);
        if (last["model"] == "flaky" && n == 1) { r.status = 503; return; }
        if (last["model"] == "denied") { r.status = 401; r.set_content(R"({"error":{"message":"bad key sekret"}})", "application/json"); return; }
        if (last["model"] == "slow") std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        if (last["model"] == "moved") { r.set_redirect("http://127.0.0.1:1/steal", 307); return; }
        const json reply = {{"choices", {{{"finish_reason", "stop"}, {"message", {{"content", kGood + "<|im_end|>"}}}, {"logprobs", {{"content", {{{"logprob", 0.0}}, {{"logprob", -0.6931471805599453}}}}}}}}}, {"usage", {{"completion_tokens", 2}}}};
        r.set_content(last["model"] == "broken" ? "{}" : reply.dump(), "application/json");
    });
    const int port = fake.bind_to_any_port("127.0.0.1");
    std::thread server([&] { fake.listen_after_bind(); });
    fake.wait_until_ready();
#if defined(_WIN32)
    _putenv_s("SURYA_TEST_KEY", "sekret");
#else
    setenv("SURYA_TEST_KEY", "sekret", 1);
#endif
    BackendConfig config;
    config.backend = "http";
    config.inference_url = "http://127.0.0.1:" + std::to_string(port);
    config.api_key_env = "SURYA_TEST_KEY";
    const auto with = [&](const std::string& model) { config.inference_model = model; calls = 0; return make_http_backend(config); };
    {
        const auto d = run_doc(*with("m"));
        EQUAL(d["text"], "Title\n\nBody");
        EQUAL(d["pages"][0]["confidence"], 0.75);
        EQUAL(authorization, "Bearer sekret");
        EQUAL(last["max_tokens"], 12288);
        CHECK(last["messages"][0]["content"][0]["image_url"]["url"].get<std::string>().rfind("data:image/png;base64,iVBOR", 0) == 0);
        CHECK(has_warning(run_doc(*with("flaky")), "backend_retry"));
        std::string message;
        try { run_doc(*with("denied")); } catch (const Error& e) { message = e.to_json().dump(); }
        CHECK(message.find("401") != std::string::npos && message.find("sekret") == std::string::npos);
        ProcessOptions once;
        once.retries = 0;
        EQUAL(code_of([&] { run_doc(*with("moved"), once); }), "backend_unavailable");
        CancelToken cancel;
        cancel.set_timeout_ms(200);
        const auto started = CancelToken::Clock::now();
        EQUAL(code_of([&] { process_document(*with("slow"), encode_png(page_image()), {}, Limits{}, cancel); }), "timeout");
        CHECK(CancelToken::Clock::now() - started < std::chrono::milliseconds(1300));
    }
    fake.stop();
    server.join();
    ProcessOptions once;
    once.retries = 0;
    EQUAL(code_of([&] { run_doc(*with("gone"), once); }), "backend_unavailable");

    // Our own server.
    TempDir temp;
    const auto source = temp.file("page.png"), ready = temp.file("ready.json");
    put(source, encode_png(page_image()));
    Script script({{Task::Ocr, kGood, "stop", "", false, 200}});
    JobManager jobs(script, Limits{}, 16);
    std::atomic<bool> interrupted{false};
    ServerConfig own;
    own.token = "tok";
    own.ready_file = ready;
    own.grace_ms = 3000;
    int result = -1;
    std::thread host([&] { result = serve_http(jobs, {{"x", 1}}, own, interrupted); });
    for (int i = 0; i < 200 && !fs::exists(to_path(ready)); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const int own_port = json::parse(read_text(ready, 1000, "ready"))["port"];
    httplib::Client client("127.0.0.1", own_port);
    client.set_read_timeout(20, 0);
    EQUAL(client.Get("/health")->status, 401);
    client.set_default_headers({{"Authorization", "Bearer tok"}});
    EQUAL(json::parse(client.Get("/health")->body)["value"]["status"], "ready");
    EQUAL(client.Get("/health", {{"Origin", "http://evil"}})->status, 403);
    EQUAL(client.Get("/health", {{"Host", "evil.example"}})->status, 403);
    EQUAL(client.Get("/nothing")->status, 404);
    const auto body = json{{"protocol", 1}, {"id", "r1"}, {"source", {{"path", source}}}}.dump();
    EQUAL(client.Post("/v1/request", body, "text/plain")->status, 415);
    const auto direct = client.Post("/v1/request", body, "application/json");
    EQUAL(direct->status, 200);
    EQUAL(json::parse(direct->body)["id"], "r1");
    EQUAL(client.Post("/v1/request", R"({"protocol":1,"id":"z","source":{"path":"/no/such"}})", "application/json")->status, 404);
    EQUAL(json::parse(client.Post("/v1/request", R"({"protocol":1,"id":"z","bad":1})", "application/json")->body)["id"], "z");
    const auto accepted = client.Post("/v1/jobs", body, "application/json");
    EQUAL(accepted->status, 202);
    const std::string job = json::parse(accepted->body)["value"]["job"];
    EQUAL(json::parse(client.Get("/v1/jobs/" + job + "?wait_ms=5000")->body)["value"]["status"], "succeeded");
    EQUAL(client.Get("/v1/jobs/" + std::string(32, '0'))->status, 404);
    const std::string second = json::parse(client.Post("/v1/jobs", body, "application/json")->body)["value"]["job"];
    EQUAL(json::parse(client.Post("/v1/jobs/" + second + "/cancel", "", "application/json")->body)["value"]["cancelled"], true);
    EQUAL(json::parse(client.Get("/v1/jobs/" + second + "?wait_ms=5000")->body)["value"]["status"], "cancelled");
    EQUAL(client.Post("/v1/shutdown", R"({"grace_ms":100})", "application/json")->status, 202);
    host.join();
    EQUAL(result, 0);
    own.host = "0.0.0.0";
    EQUAL(code_of([&] { serve_http(jobs, {}, own, interrupted); }), "invalid_options");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string group = argc > 1 ? argv[1] : "";
    data_dir = argc > 2 ? argv[2] : ".";
    try {
        if (group == "parser") test_parser();
        else if (group == "golden") run_golden(data_dir + "/golden/upstream.jsonl");
        else if (group == "oracle") run_golden(data_dir);
        else if (group == "image") test_image();
        else if (group == "document") test_document();
        else if (group == "protocol") test_protocol();
        else if (group == "jobs") test_jobs();
        else if (group == "manifest") test_manifest();
        else if (group == "http") test_http();
        else { std::cerr << "unknown group\n"; return 2; }
    } catch (const std::exception& e) {
        std::cerr << "unexpected: " << e.what() << "\n";
        ++failures;
    }
    std::cout << group << ": " << (failures ? "FAILED" : "passed") << "\n";
    return failures ? 1 : 0;
}
