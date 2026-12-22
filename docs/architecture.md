# Architecture

```
4D host ── cs.Surya.Surya ── surya-cli ── recognition ── inference backend
           one process per document,      PDF, image,     local: llama.cpp
           or one local HTTP server       prompts,        http: OpenAI-compatible
                                          parsing         fake: test fixtures
```

Three parts can be tested separately: document processing, Surya's recognition rules,
and inference. The 4D API and the document schema do not depend on the model or on
the backend.

## The CLI

C++17, one executable, no runtime dependencies besides the operating system.

| Source (`cli/src`) | Role |
| --- | --- |
| `args`, `protocol`, `jobs`, `server_stdio`, `server_http` | Command line, JSON protocol, queue, servers |
| `pdf`, `image`, `media_mac`, `media_win` | Pages: CoreGraphics on macOS, Windows.Data.Pdf on Windows |
| `processor` | Pages, tasks, retries, fallback, deadlines |
| `parser`, `compact`, `dom`, `merged_cells`, `sanitize`, `render` | From the model's answer to blocks, tables and text |
| `generator_llama`, `generator_http`, `backend` | Inference backends |
| `manifest`, `http_client`, `sha256` | Model installation |

llama.cpp is pinned to `b9037` and compiled in: with Metal on macOS, CPU only on Windows.

## Recognition

1. A PDF page is rendered at 192 dpi; an image is decoded and turned upright.
2. The page is scaled as the model expects and sent with the prompt of the task.
3. The answer, a compact form of HTML with positions, is decoded into blocks.
4. An answer that repeats itself or is cut off is tried again at another temperature.
   If that does not help, the page is read block by block, after a layout pass.
5. HTML is reduced to an allowed set of tags and attributes. Text and Markdown are
   derived from it.

## Differences from upstream Surya

Prompts, scaling, decoding, table and fallback rules follow
[Surya v0.24.1](https://github.com/datalab-to/surya/tree/2b5782bf7b671eaf745283e76bb1b8524a52e1ea).
Decoding is compared with upstream's Python code: see [testing.md](testing.md).
Deliberate differences:

- Layout answers are constrained by a grammar, where upstream uses a JSON schema.
- HTML is filtered by an allowlist. No script, style, link target or external image remains.
- A page of a single color is reported as `blank` without asking the model.
- A layout without any block on a page that is not blank is an error, not an empty result.
- Text reported over an empty region is removed, with a warning.

## The component

| Class | Role |
| --- | --- |
| `Surya` | Public API: options, requests, results |
| `_SuryaServer` | The persistent server and its HTTP client |
| `_SuryaJobs` | Asynchronous jobs in `Storage` |
| `_SuryaCodec` | Protocol decoding |
| `_CLI`, `_Process` | Generic: find the bundled executable, run it |

A request goes to the server when one runs with the same backend options, and to a new
process otherwise. Blobs and streams are written to a private temporary folder, which is
deleted afterwards. Jobs run in their own workers and wait for each other.

## Security

- The CLI uses the network only for `model fetch` and the `http` backend.
- The server accepts connections from this computer, with a random bearer token, and
  refuses requests that come from web pages. Another address needs `--allow-remote` and a token.
- Passwords and keys go through standard input. They are not on the command line, in
  files, or in error messages.
- Sizes, pages, dimensions and nesting are limited before anything is decoded.
- An existing file is only replaced with `overwrite`.
- Nothing is passed through a shell.
