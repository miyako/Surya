// The recognition pipeline: pages, retries, fallback, normalized document.
#pragma once
#include <functional>
#include <optional>
#include <string>

#include "surya/engine.hpp"
#include "surya/image.hpp"

namespace surya {

struct ProcessOptions {
    Task task = Task::Ocr;
    std::string pages;         // "1,3-5"; empty = all
    double dpi = 192;
    std::string password;
    int max_tokens = 0;        // 0 = task default
    int retries = 3;
    bool block_mode = false;   // layout + block OCR instead of full-page OCR
    std::optional<Box> region; // block task: pixels of the page image
};

using ProgressCallback = std::function<void(int done, int total)>;

// "1,3-5" -> zero-based indexes in ascending order without duplicates.
std::vector<int> parse_pages(const std::string& selection, int page_count);

json process_document(InferenceBackend& backend, const Bytes& data, const ProcessOptions& options, const Limits& limits,
                      const CancelToken& cancel, const ProgressCallback& progress = {});

}  // namespace surya
