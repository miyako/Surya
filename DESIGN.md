I reviewed all five proposals: Claude, Gemini, GPT, Grok and Meta.

My recommendation is to combine them into one implementation specification rather than simply merge their documents. There are several good ideas, but also architectural disagreements that need to be resolved before development.

The specification below establishes a single architecture, a consistent public API, explicit protocol contracts, and testable acceptance criteria.

### **Key architectural decisions**

1. **C++17, zero-Python runtime.** No Python, PyTorch or Python-dependent runtime components.
2. **Surya 2.5 as the reference OCR model.** Preserve its actual recognition prompts, preprocessing, special-token interpretation, layout labels and table handling.
3. **Native CLI + 4D component.** A standalone executable provides the inference adapter; the 4D component provides the developer-facing API.
4. **Two inference deployment options.** Native llama.cpp integration for local inference, plus an optional OpenAI-compatible HTTP backend for externally managed inference.
5. **One normalized document format.** Applications should not depend on the underlying inference backend's response format.
6. **One-shot first, persistent server second.** Keep the architecture simple while supporting model reuse, asynchronous jobs and batch processing.
7. **Security and reproducibility are requirements**, not post-release improvements.

I have also resolved the PDF, model provisioning, concurrency, cancellation and HTML-sanitization questions into explicit requirements below.

# surya-4d

## Developer Implementation Specification

**Version:** 1.0\
**Date:** 22 December 2026\
**Status:** Implementation specification\
**Target:** 4D v20+\
**Reference model:** Surya 2.5\
**Implementation language:** C++17\
**Runtime requirement:** Zero Python

---

# 1. Project objectives

Build a production-quality 4D component providing OCR, document layout analysis and table recognition using Surya 2.5.

The component must provide two layers:

1. A standalone native C++ executable responsible for image processing, inference, response parsing and document normalization.
2. A 4D component exposing a convenient, object-oriented API to 4D developers.

The system must work on macOS and Windows, support local inference without requiring Python, and optionally connect to externally managed OpenAI-compatible inference services.

## 1.1 Functional objectives

The initial release must support:

- Full-page OCR.
- Document layout recognition.
- Reading-order reconstruction.
- Table recognition and HTML representation.
- Multilingual recognition, including Japanese, Chinese and other Unicode languages.
- Image files and in-memory binary input.
- Multipage PDF documents.
- Batch processing.
- Synchronous and asynchronous execution.
- Persistent inference sessions for improved throughput.
- JSON, plain text, HTML and Markdown output.

## 1.2 Non-goals

Version 1 does not need:

- A graphical OCR editor.
- Manual correction interfaces.
- Model training or fine-tuning.
- Handwriting-specific recognition.
- Cloud document storage.
- Automatic uploading of documents to external services.
- A Python compatibility layer.
- Automatic model selection based on document content.

---

# 2. Architecture

## 2.1 Overall architecture

The architecture must separate the 4D API, native processing and inference backend.

```
                  4D APPLICATION
                        |
                        v
                  cs.Surya
                        |
                        v
                   CLI Controller
                        |
                        v
                   surya-cli
                        |
             +----------+----------+
             |                     |
             v                     v
       Local Backend          HTTP Backend
             |                     |
             v                     v
       llama.cpp             OpenAI-compatible
       llama/mtmd             inference service
             |
             v
       Surya 2.5 GGUF
             |
             v
       Vision Projector
```

The native executable owns all document-processing logic.

The 4D component must not implement OCR-specific processing independently.

## 2.2 Responsibilities

**4D component**

- Public API.
- Input validation.
- Process lifecycle.
- Batch and asynchronous job management.
- Result conversion into native 4D objects and collections.
- Error propagation.
- Temporary-file management.

**C++ executable**

- Input decoding.
- PDF rendering.
- Image normalization and resizing.
- Backend communication.
- Model initialization when using the local backend.
- Surya prompts and generation.
- Response parsing.
- Layout and table normalization.
- HTML sanitization.
- JSON serialization.

**Inference backend**

- Model execution.
- Vision encoding.
- Token generation.

The backend must not determine the public document schema.

## 2.3 Backend architecture

Two implementations are required behind one interface.

### Local backend

Use llama.cpp and libmtmd.

- Load GGUF model and projector.
- Support CPU and available GPU acceleration.
- Reuse the loaded model across requests.
- Control context size, GPU layers and thread count.
- Support cancellation and request deadlines.

### HTTP backend

Support OpenAI-compatible chat completions.

Required endpoint:

`POST /v1/chat/completions`

Requirements:

- Multimodal image input.
- Configurable model name.
- Configurable endpoint.
- Optional API key.
- Request timeout.
- TLS certificate verification.
- Structured backend errors.

The HTTP backend must not require local model files.

Both backends must produce identical normalized result structures.

The native local backend is the primary self-contained deployment. The HTTP backend is an alternative deployment, not a prerequisite.

---

# 3. Repository structure

Use `miyako/4d-component-template` as the starting point.

Recommended repository:

```
surya-4d/
  Project/
  Classes/
    Surya/
    _CLI/
    _Process/
    _SuryaJobs/

  cli/
    CMakeLists.txt
    include/
      surya/
        types.hpp
        engine.hpp
        processor.hpp
        parser.hpp
        protocol.hpp
        manifest.hpp
    src/
      main.cpp
      args.cpp
      image.cpp
      pdf.cpp
      engine.cpp
      generator_llama.cpp
      generator_http.cpp
      processor.cpp
      parser.cpp
      compact.cpp
      merged_cells.cpp
      sanitize.cpp
      manifest.cpp
      server_stdio.cpp
      server_http.cpp
      json.cpp

    prompts/
      ocr.txt
      layout.txt
      block.txt

    third_party/
    tests/

  Resources/
    bin/
      macOS/
      Windows/

    models/
      models-manifest.json

    licenses/

  Documentation/
    Classes/
      Surya.md

  docs/
    architecture.md
    protocol.md
    build.md
    models.md
    testing.md

  scripts/
    build_cli.py
    models.py
    package.py

  tests/
    fixtures/
    golden/
    host/
```

Python may be used for development and build automation. It must never be required at runtime.

---

# 4. Native executable contract

Executable name:

`surya-cli`

The executable must support:

```
surya-cli --version
surya-cli --capabilities
surya-cli --help
surya-cli --request request.json
surya-cli --serve --stdio
surya-cli --serve --http 127.0.0.1:8765
```

## 4.1 CLI options

| Option            | Description                  | Default      |
| ----------------- | ---------------------------- | ------------ |
| `--version`       | Version information          | <br>         |
| `--capabilities`  | Supported functionality      | <br>         |
| `--request`       | JSON request file            | <br>         |
| `--input`         | Input file or `-`            | Required     |
| `--output`        | Output file or stdout        | stdout       |
| `--task`          | ocr, layout, block           | ocr          |
| `--format`        | json, text, html, markdown   | json         |
| `--backend`       | local, http                  | local        |
| `--model`         | GGUF model path              | Manifest     |
| `--mmproj`        | Vision projector             | Manifest     |
| `--manifest`      | Model manifest               | Built-in     |
| `--pages`         | PDF page selection           | all          |
| `--dpi`           | PDF rendering resolution     | 192          |
| `--ctx-size`      | Context capacity             | Manifest     |
| `--threads`       | CPU threads                  | 0            |
| `--gpu-layers`    | GPU offload layers           | -1           |
| `--timeout-ms`    | Request timeout              | 600000       |
| `--max-tokens`    | Generation limit             | Task default |
| `--retries`       | Recognition retries          | 3            |
| `--block-mode`    | Block fallback               | false        |
| `--inference-url` | HTTP backend URL             | <br>         |
| `--api-key-env`   | API key environment variable | <br>         |

All options must have documented types, ranges and validation.

No arbitrary shell arguments may be forwarded from the 4D API.

## 4.2 Exit codes

| Code | Meaning                          |
| ---- | -------------------------------- |
| 0    | Success                          |
| 2    | Invalid arguments or request     |
| 3    | Input or document decoding error |
| 4    | Model or manifest error          |
| 5    | Inference error                  |
| 6    | Server or transport error        |
| 7    | Timeout                          |
| 8    | Cancellation                     |
| 9    | Internal error                   |

Machine-readable errors must accompany failures whenever the protocol permits.

---

# 5. Supported operations

## 5.1 OCR

Task: `ocr`

Recognize an entire page and return structured blocks.

The output must preserve:

- Text.
- Original reading order.
- Block labels.
- Bounding boxes.
- HTML representation.
- Confidence when available.

## 5.2 Layout

Task: `layout`

Recognize document structure without requiring complete text recognition.

Return:

- Layout labels.
- Bounding boxes.
- Reading order.
- Element counts when available.

## 5.3 Block OCR

Task: `block`

Recognize an individual cropped document region.

This operation is used internally for fallback recognition and table recovery.

It may also be exposed through the public API.

## 5.4 Table recognition

Table recognition should initially be implemented through Surya's full-page and block recognition capabilities.

Requirements:

- Preserve table structure.
- Preserve merged cells when detectable.
- Produce valid HTML.
- Retain original geometry.
- Support tables spanning multiple document regions.

Do not introduce an independent table-recognition model in version 1.

---

# 6. Recognition pipeline

This section is particularly important.

The adapter must reproduce Surya 2.5's actual inference behaviour rather than treating it as a generic vision-language model.

## 6.1 Upstream compatibility

Use a pinned Surya source revision as the behavioural reference.

Relevant upstream functionality includes:

- Recognition prompts.
- Image preprocessing.
- Compact block encoding.
- Layout parsing.
- Full-page HTML parsing.
- Merged-cell conversion.

The exact prompt strings and parser semantics must be preserved.

Maintain a separate compatibility test suite against frozen upstream examples.

## 6.2 Image preprocessing

The initial preprocessing profile must reproduce Surya's reference constraints:

- Preserve aspect ratio.
- Maximum image dimensions of 3072 × 2048 pixels.
- Dimensions aligned to multiples of 28.
- Avoid unintended cropping.
- Maintain a coordinate transformation between processed and original images.

Use Lanczos3 resampling when resizing.

All resulting bounding boxes must be mapped back to original page coordinates.

## 6.3 Recognition prompts

Store prompts as version-controlled files.

Initial prompts:

**OCR**

```
OCR this image to HTML. Each block is a div with data-label and data-bbox (x0 y0 x1 y1, normalized 0-1000).
```

**Layout**

```
Output the layout of this image as JSON. Each entry is a dict with "label", "bbox", and "count" fields. Bbox is x0 y0 x1 y1, normalized 0-1000.
```

**Block**

```
OCR this block image to HTML.
```

The prompts must be verified against the exact pinned model revision before release.

Do not expose arbitrary prompt editing in the public API initially.

## 6.4 Generation

Initial generation policy:

- Temperature: 0.
- Greedy decoding on the first attempt.
- Task-specific token limits.
- Bounded retries.
- Repetition detection.
- Explicit stopping conditions.
- Cancellation checks during generation.

The model must not silently return an incomplete document as a complete result.

Record generation termination status.

## 6.5 Recognition fallback

When full-page OCR is incomplete or structurally invalid:

1. Run layout recognition.
2. Extract individual blocks.
3. Crop each block with a small padding.
4. Run block OCR.
5. Reassemble the result in reading order.
6. Mark skipped visual-only elements.
7. Record that fallback recognition was used.

Do not run fallback unnecessarily on successfully recognized pages.

The document-level deadline applies to the entire pipeline, including retries and fallback.

## 6.6 Blank-page handling

Detect blank pages before expensive fallback processing.

Use image brightness and channel variance as initial criteria.

Avoid returning spurious text blocks on blank pages.

Preserve the original page result and report blank-page status.

---

# 7. Canonical document schema

The public result format must be independent of the inference backend.

Protocol version: `1`

Schema identifier: `surya.document`

## 7.1 Document

```
{
  "schema": "surya.document",
  "schema_version": "1.0",
  "engine": "surya-4d",
  "model": "surya-2.5",
  "task": "ocr",
  "page_count": 1,
  "pages": [],
  "text": "Extracted document text",
  "warnings": [],
  "timing_ms": {
    "total": 1200
  }
}
```

## 7.2 Page

```
{
  "page": 1,
  "width": 1654,
  "height": 2339,
  "rotation": 0,
  "blank": false,
  "blocks": []
}
```

Page numbering is one-based.

## 7.3 Block

```
{
  "id": 0,
  "label": "Text",
  "raw_label": "Text",
  "reading_order": 0,
  "bbox": [120.0, 88.0, 640.0, 142.0],
  "polygon": [
    [120.0, 88.0],
    [640.0, 88.0],
    [640.0, 142.0],
    [120.0, 142.0]
  ],
  "text": "Recognized text",
  "html": "<p>Recognized text</p>",
  "confidence": null,
  "skipped": false
}
```

## 7.4 Coordinate convention

All bounding boxes use:

- Origin: top-left.
- Units: pixels.
- Reference: original page dimensions.
- Format: `[x0, y0, x1, y1]`.

Coordinates may be floating-point values.

Polygons are optional when the model does not provide sufficient geometry.

Confidence must be `null` when unavailable. Never fabricate confidence values.

Unknown labels must be preserved.

## 7.5 Error schema

```
{
  "ok": false,
  "error": {
    "code": "model_missing",
    "message": "Required model file is missing",
    "details": {
      "file": "surya-2.5.gguf"
    }
  }
}
```

Use stable error codes:

- invalid_request
- invalid_options
- unsupported_task
- unsupported_format
- unsupported_input
- source_not_found
- source_unreadable
- source_too_large
- model_missing
- model_mismatch
- backend_unavailable
- inference_failed
- timeout
- cancelled
- busy
- internal

---

# 8. Output formats

| Format   | Purpose                      |
| -------- | ---------------------------- |
| json     | Complete structured document |
| text     | Flattened recognized text    |
| html     | HTML representation          |
| markdown | Markdown document            |

JSON is the canonical representation.

Other formats must be generated from the normalized document representation rather than independently from raw model output.

HTML must be sanitized before returning it.

---

# 9. Input handling

## 9.1 Images

Required:

- PNG
- JPEG
- TIFF

Optional:

- WebP
- BMP

SVG is not required as an input format in version 1.

## 9.2 PDF

PDF support should be included in the initial product release.

Use MuPDF or another suitable native PDF rendering implementation.

Requirements:

- Multipage documents.
- Page selection.
- Rotation handling.
- Configurable DPI.
- Page-at-a-time rendering.
- Encrypted PDF detection.
- Explicit password support.
- Bounded memory usage.

MuPDF licensing and redistribution must be reviewed before packaging.

## 9.3 In-memory input

Support:

- 4D.Blob.
- File.
- Supported stream input.

Blob input must not require base64 encoding.

Prefer stdin binary transfer or a managed temporary file.

For large inputs, use bounded copying and clean temporary resources after completion.

## 9.4 Resource limits

Initial configurable defaults:

| Resource             | Default      |
| -------------------- | ------------ |
| Input size           | 512 MiB      |
| PDF pages            | 1000         |
| Image width/height   | 10000 pixels |
| Single decoded image | 512 MiB      |
| Output JSON          | 256 MiB      |
| Document timeout     | 600 seconds  |

Validate resource limits before processing.

---

# 10. Native communication protocol

The executable must support both one-shot and persistent execution.

## 10.1 One-shot

The 4D component sends a request and receives one complete response.

This is the preferred initial integration method.

## 10.2 Persistent stdio

Use UTF-8 JSONL.

One request per line and one response per line.

Example:

```
{
  "protocol": 1,
  "id": "request-001",
  "task": "ocr",
  "source": {
    "path": "/tmp/document.png"
  },
  "options": {
    "timeout_ms": 600000
  },
  "output": {
    "format": "json"
  }
}
```

Response:

```
{
  "protocol": 1,
  "id": "request-001",
  "ok": true,
  "value": {
    "schema": "surya.document",
    "pages": []
  }
}
```

The request ID must always be preserved.

Logs must never be written to stdout.

Binary payloads should use a separate framed protocol if required. Do not introduce unnecessary base64 expansion.

## 10.3 HTTP server

Optional persistent local HTTP mode.

Required endpoints:

| Method | Endpoint             | Purpose           |
| ------ | -------------------- | ----------------- |
| GET    | /health              | Health            |
| GET    | /v1/capabilities     | Capabilities      |
| POST   | /v1/request          | Recognition       |
| POST   | /v1/jobs             | Asynchronous job  |
| GET    | /v1/jobs/{id}        | Job status        |
| POST   | /v1/jobs/{id}/cancel | Cancellation      |
| POST   | /v1/shutdown         | Graceful shutdown |

Bind to loopback by default.

Remote access requires explicit configuration and authentication.

---

# 11. Model management

## 11.1 Model files

Reference repository:

`datalab-to/surya-ocr-2.5-gguf`

The model and vision projector are a required pair.

Support at least:

- BF16 reference profile.
- Q8_0 deployment profile.

The Q8_0 profile should be the recommended default where memory usage is important.

Do not hardcode unverified model revisions or checksums.

## 11.2 Manifest

Provide:

`Resources/models/models-manifest.json`

The manifest must include:

- Model identifier.
- Source repository.
- Pinned revision.
- Model filename.
- Projector filename.
- File sizes.
- SHA-256 hashes.
- Quantization.
- Architecture.
- Required llama.cpp revision.
- Required inference capabilities.
- License information.

Example:

```
{
  "schema": 1,
  "models": [
    {
      "id": "surya-2.5-q8",
      "repository": "datalab-to/surya-ocr-2.5-gguf",
      "revision": "PINNED_REVISION",
      "quantization": "Q8_0",
      "files": [
        {
          "name": "surya-2.5-Q8_0.gguf",
          "role": "model",
          "sha256": "PINNED_HASH"
        },
        {
          "name": "surya-2.5-mmproj.gguf",
          "role": "vision_projector",
          "sha256": "PINNED_HASH"
        }
      ]
    }
  ]
}
```

Placeholders must be replaced with actual verified values before release.

## 11.3 Provisioning

Model weights should be stored outside the component binary bundle.

Recommended locations:

- macOS: `~/Library/Application Support/4D/surya-4d/models/`
- Windows: `%LOCALAPPDATA%/4D/surya-4d/models/`

Provide model-management commands:

```
surya-cli model list
surya-cli model fetch surya-2.5-q8
surya-cli model verify surya-2.5-q8
surya-cli model inspect surya-2.5-q8
```

Downloads must:

- Use HTTPS.
- Support resuming.
- Verify file size and SHA-256.
- Use atomic replacement.
- Preserve model provenance.
- Never overwrite valid existing models without authorization.

Model redistribution must remain disabled until the specific model license has been reviewed.

The component must support user-provided model files.

---

# 12. C++ implementation

## 12.1 Language

C++17.

Use RAII for resources.

No exception may escape across a thread or process boundary.

Use structured errors.

## 12.2 Module responsibilities

| Module          | Responsibility              |
| --------------- | --------------------------- |
| args            | CLI parsing                 |
| protocol        | JSON request/response       |
| image           | Image decoding and resizing |
| pdf             | PDF rasterization           |
| engine          | Inference abstraction       |
| generator_llama | Local inference             |
| generator_http  | Remote inference            |
| processor       | Recognition pipeline        |
| parser          | Surya output parsing        |
| compact         | Compact token decoding      |
| merged_cells    | Table normalization         |
| sanitize        | HTML sanitization           |
| manifest        | Model verification          |
| server_stdio    | Persistent stdio            |
| server_http     | HTTP server                 |

## 12.3 Backend abstraction

Use one common interface:

```
class InferenceBackend {
public:
    virtual ~InferenceBackend() = default;

    virtual Result generate(
        const Image& image,
        Task task,
        const GenerationOptions& options,
        const CancelToken& cancel
    ) = 0;
};
```

The processor must not depend on backend-specific classes.

This makes it possible to test recognition and parsing independently from actual model inference.

## 12.4 Dependencies

Preferred dependencies:

- llama.cpp and libmtmd for local inference.
- nlohmann/json for JSON.
- cpp-httplib for HTTP.
- stb_image, Wuffs or equivalent for image decoding.
- MuPDF for PDF rendering.
- A small SHA-256 implementation.

Pin all third-party dependencies.

Avoid unnecessary dependencies and shared runtime requirements.

---

# 13. 4D public API

Public namespace:

`cs.Surya`

The public interface should be simple and consistent.

## 13.1 Constructor

```
$surya:=cs.Surya.new($options)
```

Options:

```
{
  "backend": "local",
  "model": "surya-2.5-q8",
  "modelPath": "",
  "backendURL": "",
  "apiKeyEnv": "",
  "timeoutMs": 600000,
  "dpi": 192,
  "gpuLayers": -1,
  "threads": 0,
  "autoStart": false
}
```

All constructor options are optional.

The constructor must not load the model automatically unless `autoStart` is enabled.

## 13.2 Core methods

### Information

```
version()
capabilities()
models()
verifyModel()
```

### Synchronous recognition

```
ocrFile($file; $options)
ocrBlob($blob; $filename; $options)
ocrStream($stream; $filename; $options)

layoutFile($file; $options)
blockFile($file; $options)

convertFile($file; $options)
```

`convertFile` is an alias for the general document-processing operation.

### Batch operations

```
ocrBatch($files; $options)
convertBatch($files; $options)
convertFolder($folder; $options)
```

Requirements:

- Deterministic ordering.
- Bounded concurrency.
- Independent errors per document.
- No unauthorized output overwriting.

### Asynchronous operations

```
convertAsync($source; $options; $callback)
getJob($jobId)
cancel($jobId)
```

The callback must execute exactly once for each accepted job.

### Server lifecycle

```
startServer($options)
stopServer()
terminate($timeoutMs)
```

`terminate()` must be safe to call multiple times.

It must not terminate externally managed inference services.

## 13.3 Return values

All public methods should use one consistent convention.

Success:

```
{
  "ok": true,
  "value": {},
  "jobId": null
}
```

Failure:

```
{
  "ok": false,
  "error": {
    "code": "source_not_found",
    "message": "Input file not found",
    "details": {}
  },
  "jobId": null
}
```

Asynchronous acceptance:

```
{
  "ok": true,
  "jobId": "uuid",
  "status": "queued"
}
```

Use native 4D Object, Collection, Text, Boolean, Number, Null, Blob and File representations.

Preserve Unicode without conversion or loss.

## 13.4 Process management

Implement the process layer using the component template's established abstractions.

Requirements:

- Executable path resolution.
- Safe argument-vector handling.
- Binary stdin support.
- stdout and stderr capture.
- Timeouts.
- Cancellation.
- Graceful shutdown.
- Forced termination after a grace period.
- Exit-code handling.
- Temporary-resource cleanup.

Never build shell commands by concatenating caller-controlled strings.

---

# 14. Concurrency and lifecycle

## 14.1 One-shot mode

One active document per process.

Suitable for simple integration and debugging.

## 14.2 Persistent mode

Keep the model loaded between requests.

Default:

- One inference worker.
- Bounded FIFO queue.
- Maximum 16 outstanding requests.
- One active inference per model context unless backend capacity explicitly supports more.

Do not assume concurrent model inference improves throughput.

## 14.3 Cancellation

Cancellation must:

1. Stop scheduling additional pages.
2. Stop waiting for inference where possible.
3. Release decoded image memory.
4. Clean temporary files.
5. Return a structured cancellation result.

A cancelled document must never be reported as successfully completed.

## 14.4 Timeouts

Use layered timeouts:

| Operation                  | Default     |
| -------------------------- | ----------- |
| Connection                 | 5 seconds   |
| Model startup              | 120 seconds |
| Document processing        | 600 seconds |
| Graceful server shutdown   | 30 seconds  |
| Forced process termination | 5 seconds   |

The document timeout covers all pages and fallback operations.

---

# 15. Security

Mandatory requirements:

- Never execute arbitrary shell commands.
- Never log API keys.
- Never log document contents by default.
- Never send documents to an unconfigured remote endpoint.
- Validate all model responses.
- Sanitize generated HTML.
- Protect temporary files.
- Prevent path traversal.
- Restrict recursive folder processing.
- Enforce resource limits.
- Verify model hashes.
- Use TLS verification for remote backends.
- Bind local HTTP servers to loopback.
- Require authentication for remote access.
- No telemetry by default.

HTML is untrusted content even after sanitization.

The sanitizer must remove scripts, event-handler attributes, dangerous URLs, embedded objects and other executable content.

Use deterministic parsing rather than applying complex regular expressions to arbitrary model-generated HTML.

---

# 16. Testing

Testing must be independent of actual model availability wherever possible.

## 16.1 Native unit tests

Test:

- Request validation.
- JSON serialization.
- Image decoding.
- Image resizing.
- Coordinate transformation.
- Blank-page detection.
- Compact block parsing.
- Merged-cell conversion.
- HTML sanitization.
- Model manifest verification.
- Cancellation.
- Timeout handling.

## 16.2 Golden tests

Create a frozen corpus containing:

- English documents.
- Japanese documents.
- Chinese documents.
- Arabic documents.
- Multicolumn layouts.
- Tables.
- Merged cells.
- Equations.
- Headers and footers.
- Blank pages.
- Scanned PDFs.
- Mixed image orientations.

Golden tests must compare structural results, not only extracted text.

For bounding boxes, allow reasonable numerical tolerance.

Include malformed and truncated model responses.

## 16.3 Backend tests

Test both local and HTTP backends.

A fake inference backend must be available for deterministic tests.

It should allow parser, protocol, cancellation and lifecycle testing without loading a real model.

## 16.4 4D host tests

Mandatory tests:

| ID  | Test                 |
| --- | -------------------- |
| H01 | Constructor          |
| H02 | Version              |
| H03 | Capabilities         |
| H04 | Model verification   |
| H05 | File OCR             |
| H06 | Blob OCR             |
| H07 | PDF OCR              |
| H08 | Layout               |
| H09 | Table recognition    |
| H10 | Batch processing     |
| H11 | Folder processing    |
| H12 | Async callback       |
| H13 | Cancellation         |
| H14 | Timeout              |
| H15 | Missing file         |
| H16 | Missing model        |
| H17 | Server startup       |
| H18 | Server shutdown      |
| H19 | Repeated termination |
| H20 | Unicode preservation |

## 16.5 Packaging tests

Verify:

- macOS universal binary.
- Windows x64 executable.
- No Python runtime dependency.
- No developer-specific library paths.
- Correct component resource layout.
- Model manifest included.
- Third-party license notices included.

---

# 17. Build and platform requirements

## macOS

- arm64.
- x86_64.
- Universal executable assembled using `lipo`.
- Minimum deployment target 12.0.
- Metal acceleration where supported.
- Accelerate framework where appropriate.
- No Homebrew runtime dependency.

## Windows

- x64.
- MSVC.
- Static MSVC runtime (`/MT`).
- GPU acceleration where supported.
- No Visual C++ redistributable dependency where static linking is feasible.

## Linux

Linux is not a required initial 4D distribution target.

It should remain possible to build the CLI for development and automated testing.

## Static linking

Statically link third-party libraries where practical.

System frameworks and operating-system libraries may remain dynamic.

Inspect all release binaries with:

- `otool -L`
- `lipo`
- `dumpbin /dependents`

Document any unavoidable system dependencies.

---

# 18. Documentation deliverables

The developer must provide:

| File                           | Required content                 |
| ------------------------------ | -------------------------------- |
| README.md                      | Installation and usage           |
| docs/architecture.md           | System architecture              |
| docs/protocol.md               | JSON and JSONL specifications    |
| docs/build.md                  | Build instructions               |
| docs/models.md                 | Model provisioning and licensing |
| docs/testing.md                | Test procedures                  |
| Documentation/Classes/Surya.md | Complete 4D API reference        |
| Resources/licenses/            | Third-party license notices      |

Provide working examples for:

- Basic OCR.
- PDF OCR.
- Blob OCR.
- Layout extraction.
- Table extraction.
- Batch processing.
- Asynchronous processing.
- Persistent server operation.
- External HTTP inference.

---

# 19. Implementation milestones

Development should follow this order.

### Milestone 1 — Project foundation

- Initialize the 4D component template.
- Establish repository structure.
- Implement CLI skeleton.
- Implement version and capabilities.
- Establish build system.

### Milestone 2 — Inference

- Integrate llama.cpp and libmtmd.
- Load Surya 2.5 GGUF.
- Implement model manifest.
- Implement one-page OCR.
- Verify prompt compatibility.

### Milestone 3 — Recognition pipeline

- Image preprocessing.
- Compact token parsing.
- Layout parsing.
- HTML parsing.
- Merged-cell handling.
- Coordinate normalization.
- Fallback recognition.

### Milestone 4 — Document processing

- File input.
- Blob input.
- PDF rendering.
- Multipage processing.
- Output formats.

### Milestone 5 — Protocols

- One-shot JSON.
- Persistent JSONL.
- Error handling.
- Cancellation.
- HTTP backend.

### Milestone 6 — 4D integration

- Public `cs.Surya` class.
- Process controller.
- File and Blob methods.
- Result conversion.
- Batch operations.

### Milestone 7 — Persistent execution

- Model reuse.
- Job queue.
- Async methods.
- Job status.
- Cancellation.
- Server lifecycle.

### Milestone 8 — Release

- macOS universal build.
- Windows x64 build.
- Integration tests.
- Packaging.
- Documentation.
- Licensing review.

---

# 20. Definition of done

The project is complete when all the following conditions are met:

1. The component installs and works in a supported 4D environment.
2. The native executable runs without Python.
3. Surya 2.5 performs real OCR using the pinned GGUF model.
4. The model and vision projector are correctly verified.
5. OCR, layout and table extraction work.
6. PDF and image input work.
7. Unicode is preserved.
8. Bounding boxes map correctly to original page coordinates.
9. Results use the documented canonical schema.
10. HTML output is sanitized.
11. Synchronous and asynchronous APIs work.
12. Batch processing works.
13. Cancellation and timeouts work.
14. Persistent inference reuses the loaded model.
15. Both local and HTTP backends work.
16. All mandatory acceptance tests pass.
17. macOS and Windows binaries are packaged.
18. Documentation and licensing notices are complete.

---

# 21. Outstanding decisions before release

These are implementation or release gates, not reasons to weaken the architecture.

1. Exact Surya model repository revision.
2. Exact llama.cpp revision compatible with the model.
3. Verified GGUF and projector hashes and sizes.
4. Final PDF rendering dependency and licensing.
5. Model redistribution permissions.
6. Minimum supported 4D version.
7. GPU backend support matrix.
8. Final memory and performance benchmarks.

No unverified model hash, dependency revision or licensing assumption may be included in a production release.

---

# Final architectural principle

The most important design decision is to treat Surya as an inference engine behind a stable document-processing interface.

The 4D developer should not need to know:

- Which GGUF model is loaded.
- Whether inference is local or remote.
- How image resizing works.
- How Surya encodes its special tokens.
- How layout coordinates are decoded.
- How merged table cells are reconstructed.

The developer should simply provide a document and receive a predictable, structured document result.

**The public 4D API and canonical document schema must remain stable even if the inference backend, model version or internal implementation changes in the future.**

## **My additional recommendation**

I would make one architectural decision especially important during implementation: **keep the recognition pipeline independent from the inference backend**.

This gives the project three independently testable parts:

- Image/document processing.
- Surya-specific recognition and parsing.
- Inference execution.

It also makes future model upgrades considerably easier without breaking existing 4D applications.

The first development milestone should be a working native CLI that recognizes one real image and produces the canonical JSON document. Only after that works should the developer build the complete 4D wrapper.