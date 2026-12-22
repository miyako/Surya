# Protocol 1

UTF-8 JSON everywhere. Unknown fields are refused, with their name in `details.field`.

## Request

```json
{
  "protocol": 1,
  "id": "r-1",
  "task": "ocr",
  "source": {"path": "/scans/invoice.pdf"},
  "options": {"pages": "1-3", "dpi": 192, "timeout_ms": 600000},
  "output": {"format": "json"}
}
```

Only `protocol` and `source.path` are required.

| Field | Values |
| --- | --- |
| `task` | `ocr`, `layout`, `block` |
| `options` | `pages`, `dpi` (36–1200), `password`, `timeout_ms`, `max_tokens`, `retries` (0–10), `block_mode`, `region` (`[x0,y0,x1,y1]`) |
| `output` | `format` (`json`, `text`, `markdown`, `html`), `path`, `overwrite` |

## Response

```json
{"protocol": 1, "id": "r-1", "ok": true, "value": {"schema": "surya.document"}}
{"protocol": 1, "id": "r-1", "ok": false, "error": {"code": "source_not_found", "message": "The file does not exist", "details": {"field": "source.path"}}}
```

With `json`, `value` is the document described in the
[class reference](../component/Surya/Documentation/Classes/Surya.md#recognition). With another
format, or with `output.path`, it is `{"schema": "surya.output", "format", "content" or "path" and "bytes", "page_count",
"complete", "warnings", "timing_ms"}`.

| Block field | |
| --- | --- |
| `label` | `Text`, `SectionHeader`, `Table`, `Picture`, `Equation`, … `raw_label` is the model's own word |
| `bbox`, `polygon` | Pixels of the page image after rotation, origin at the top left |
| `html`, `markdown`, `text` | Content; `count` instead for the `layout` task |
| `confidence` | 0 to 1, for the page's answer as a whole |

| Warning | |
| --- | --- |
| `repetition_retry`, `backend_retry` | A page needed another attempt |
| `fallback_used` | A page was read block by block |
| `page_failed`, `block_incomplete`, `table_incomplete` | Something is missing; `complete` is false |
| `table_recovered` | A cut table was closed |
| `blank_page_output_ignored`, `blank_block_dropped` | Text over an empty area was removed |
| `dpi_reduced` | A page would have exceeded the size limit |

## One document

```sh
surya-cli --request - < request.json
```

The response is on standard output, also when it is an error. With `--secrets-stdin`, the
first line is `{"api_key": "…"}` and the request follows.

`surya-cli --input FILE` takes the same options from the command line. It prints the result
itself, and errors as JSON on standard error.

| Exit code | |
| --- | --- |
| 0 | Success |
| 2 | Arguments or request |
| 3 | Document |
| 4 | Model |
| 5 | Inference |
| 6 | Backend or server |
| 7 | Deadline |
| 8 | Cancelled |
| 9 | Internal |

## JSON lines

`surya-cli --serve --stdio` reads one request per line and writes one response per line.
Documents are processed in order. Control lines are answered at once:

```json
{"protocol": 1, "id": "c-1", "op": "cancel", "target": "r-1"}
```

`op` is `cancel`, `status`, `capabilities` or `shutdown`. At the end of the input, the
accepted documents are finished before the process ends.

## HTTP

```sh
SURYA_TOKEN=… surya-cli --serve --http 127.0.0.1:0 --token-env SURYA_TOKEN --ready-file ready.json
```

Port 0 chooses a free one. When the model is loaded, `{"protocol":1,"event":"ready","host":…,"port":…}`
is printed and written to the ready file. `--secrets-stdin` takes the token from
`{"token": "…"}` on standard input; `--exit-on-stdin-eof` ends the server with its parent.

| Request | |
| --- | --- |
| `GET /health` | State |
| `GET /v1/capabilities` | Tasks, limits, devices |
| `POST /v1/request` | Process one request and wait |
| `POST /v1/jobs` | Queue a request; 202 with `value.job` |
| `GET /v1/jobs/{job}?wait_ms=30000` | `value.status`, `value.progress`, and `value.response` once finished |
| `POST /v1/jobs/{job}/cancel` | Cancel |
| `POST /v1/shutdown` | `{"grace_ms": 30000}` |

Send `Authorization: Bearer …` and `Content-Type: application/json`. A full queue gives 429
with `busy`.
