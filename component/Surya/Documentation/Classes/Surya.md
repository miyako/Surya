# Surya

Document OCR, layout analysis and table recognition with the Surya 2.5 model.
Everything runs on this computer unless you choose the `http` backend.

```4d
var $surya : cs.Surya.Surya
var $result : Object
$surya:=cs.Surya.Surya.new()
$result:=$surya.ocrFile(File("/PACKAGE/invoice.pdf"))
If ($result.ok)
	ALERT($result.value.text)
Else
	ALERT($result.error.message)
End if
```

Host code uses `cs.Surya.Surya` (namespace, then class). The model is a separate
download: see [fetchModel()](#fetchmodeloptions).

## Results

Every method returns an Object and never raises a 4D error for a bad document.

| Case | Shape |
| --- | --- |
| Success | `{ok: True; value: Object; jobId: Null}` |
| Failure | `{ok: False; error: {code; message; details}; jobId: Null}` |
| Accepted job | `{ok: True; jobId: Text; status: "queued"}` |

| `error.code` | Meaning |
| --- | --- |
| `invalid_request`, `invalid_options` | A parameter is wrong; `details.field` names it |
| `source_not_found`, `source_unreadable`, `source_too_large`, `unsupported_input` | The document cannot be used |
| `model_missing`, `model_mismatch` | The model is not installed, or a file is damaged |
| `backend_unavailable` | The CLI, the local server or the external service cannot be used |
| `inference_failed` | The model gave no usable answer |
| `timeout`, `cancelled`, `busy` | Stopped by a deadline, by you, or refused because the queue is full |
| `internal` | Anything else |

## Constructor

`cs.Surya.Surya.new({options : Object})`

Nothing is started or loaded, unless `autoStart` is True. A wrong option is
reported by every later call as `invalid_options`.

| Option | Default | Description |
| --- | --- | --- |
| `backend` | `"local"` | `"local"` runs the model here; `"http"` uses an OpenAI-compatible service |
| `model` | `"surya-2.5-q8"` | Model name; `"surya-2.5-bf16"` is the larger, unquantized one |
| `modelPath`, `mmprojPath` | `""` | Use these GGUF files (CLI paths) instead of an installed model |
| `modelsPath` | `""` | Models folder. Default: the user's application data folder |
| `gpuLayers` | `-1` | `-1` uses the GPU when there is one, `0` only the CPU |
| `threads` | `0` | CPU threads, `0` chooses |
| `ctxSize` | `0` | Context size, `0` takes the model's value |
| `backendURL`, `backendModel` | `""` | Address and model name of the `http` service |
| `apiKey` | `""` | Its key. Sent to the CLI through standard input, never on the command line |
| `apiKeyEnv` | `""` | Or: the environment variable that holds the key |
| `timeoutMs` | `600000` | Deadline for one document |
| `startupTimeoutMs` | `120000` | Deadline for loading the model |
| `dpi` | `192` | Resolution at which PDF pages are rendered |
| `autoStart` | `False` | Call `startServer()` at once; see `This.serverStatus` |

## Recognition

| Method | Purpose |
| --- | --- |
| `ocrFile(file; {options})` | Text, structure and tables of a document |
| `ocrBlob(blob; filename; {options})` | The same for a Blob or a `4D.Blob` |
| `ocrStream(fileHandle; filename; {options})` | The same, read from an open `4D.FileHandle` |
| `layoutFile(file; {options})` | Positions and labels of the blocks, without text |
| `blockFile(file; {options})` | One text block; use `region` to select it |
| `convertFile(file; {options})` | General form; `options.task` is `"ocr"`, `"layout"` or `"block"` |

Input: PDF, PNG, JPEG, TIFF, BMP and WebP (recognized by content, not by name).

| Option | Default | Description |
| --- | --- | --- |
| `format` | `"json"` | `"json"`, `"text"`, `"markdown"` or `"html"` |
| `pages` | all | For example `"1,3-5"` |
| `password` | | PDF password |
| `dpi`, `timeoutMs` | constructor | Override for this call |
| `blockMode` | `False` | Find the layout first, then read every block separately. Slower, for dense pages |
| `region` | | `[x0, y0, x1, y1]` in page pixels, for the `block` task |
| `maxTokens`, `retries` | `0`, `3` | Generation limit (0: task default) and repeated attempts |
| `outputFile` | | A `4D.File` to write; the result then carries `path` instead of the text |
| `overwrite` | `False` | Allow an existing `outputFile` to be replaced |

With `"json"`, `value` is the document:

```json
{
  "schema": "surya.document", "schema_version": "1.0", "page_count": 1, "complete": true,
  "text": "Invoice 1042\n…",
  "pages": [{
    "page": 1, "width": 840, "height": 600, "rotation": 0, "blank": false,
    "status": "complete", "confidence": 0.97,
    "blocks": [{
      "id": 0, "reading_order": 0, "label": "SectionHeader",
      "bbox": [58.8, 36.6, 308.3, 79.2],
      "polygon": [[58.8, 36.6], [308.3, 36.6], [308.3, 79.2], [58.8, 79.2]],
      "html": "<h1>Invoice 1042</h1>", "markdown": "# Invoice 1042", "text": "Invoice 1042"
    }]
  }],
  "warnings": []
}
```

Coordinates are pixels of the page image after rotation, with the origin at the
top left. `complete` is False when a page failed or was cut off: check it, and
`warnings`, before you rely on a result. With another format, `value.content`
holds the text.

```4d
// Tables: HTML keeps merged cells, Markdown is used where the table is regular
$result:=$surya.ocrFile($file)
For each ($page; $result.value.pages)
	$tables:=$page.blocks.query("label = :1"; "Table")
End for each

// A scanned document stored in a record
$result:=$surya.ocrBlob([Scan]Image; "scan.tif"; New object("format"; "markdown"))

// Where are the pictures?
$result:=$surya.layoutFile($file)
$pictures:=$result.value.pages[0].blocks.query("label = :1"; "Picture")
```

## Batches

| Method | Purpose |
| --- | --- |
| `ocrBatch(files; {options})` | OCR of a Collection of File |
| `convertBatch(files; {options})` | The same with `options.task` |
| `convertFolder(folder; {options})` | Every supported document of a folder; `recursive: True` includes subfolders |

Documents are processed one after the other, in order. One that fails does not
stop the others: `value` is `{documents; succeeded; failed}`, and each entry of
`documents` has `path`, `ok` and `value` or `error`. With `outputFolder`, one file
per document is written, named after the document (`invoice.pdf.md`).

The model is loaded once for the whole batch.

```4d
$result:=$surya.convertFolder(Folder("/PACKAGE/scans"); New object(\
	"format"; "markdown"; \
	"outputFolder"; Folder("/PACKAGE/text")))
```

## Asynchronous jobs

`convertAsync(source; options; callback)` returns at once. `source` is a File, a
Blob or a FileHandle. The callback Formula receives, as `$1`, the same Object a
synchronous call returns, with `jobId` filled in. It is called **exactly once** per accepted
job, also after a failure or a cancellation, and runs in the job's own worker:
use `CALL FORM` to update a form.

```4d
$job:=$surya.convertAsync($file; New object("format"; "text"); Formula(OnOcrDone($1)))
…
$surya.cancel($job.jobId)
```

| Method | Result |
| --- | --- |
| `getJob(jobId)` | `value.status`: `queued`, `running`, `succeeded`, `failed` or `cancelled`; `value.result` once finished |
| `cancel(jobId)` | `value.cancelled`: True if the job was still waiting or running |

Jobs run one at a time, in order; up to 16 can wait. The last 64 results are kept.

## Local server

Loading the model takes a few seconds. `startServer()` keeps it in memory, and every
later call of any `Surya` object with the same backend options uses it.

| Method | Purpose |
| --- | --- |
| `startServer({options})` | Start and wait until ready; option `startupTimeoutMs` |
| `stopServer()` | Finish the current document (30 seconds at most), then stop |
| `terminate({timeoutMs})` | Cancel every job, stop the server. May be called again, from any instance |

The server listens on `127.0.0.1` only, on a free port, with a random token. It
ends by itself if 4D ends. There is one server per application; another configuration
gets `busy` until `stopServer()`. An external service (`http`) is never stopped.

```4d
// On Startup
cs.Surya.Surya.new().startServer()
// On Exit
cs.Surya.Surya.new().terminate()
```

## Information and models

| Method | Purpose |
| --- | --- |
| `version()` | `value` is `{"protocol":1,"version":"21.0.0"}` |
| `capabilities()` | Tasks, formats, limits and GPU devices |
| `models()` | Known models, their license and whether they are installed |
| `verifyModel({model})` | Check the SHA-256 of every file |

### fetchModel({options})

Downloads the model from Hugging Face (about 0.84 GB for `surya-2.5-q8`), resumes an
interrupted download and verifies its hashes. This is the only method that uses
the Internet with the `local` backend.

```4d
$result:=$surya.fetchModel(New object("acceptLicense"; True))
```

Options: `model`, `acceptLicense`, `replace`, `timeoutMs` (one hour).

**Read the model's license before you pass `acceptLicense`.** It is separate from the
license of this component, and does not allow commercial use by organizations with
more than 5M USD in revenue or funding, or competing with Datalab, unless they have an
agreement with Datalab: [model page](https://huggingface.co/datalab-to/surya-ocr-2.5-gguf).

## External inference service

```4d
$surya:=cs.Surya.Surya.new(New object(\
	"backend"; "http"; \
	"backendURL"; "https://ocr.example.com"; \
	"apiKey"; $key))
```

Any server with an OpenAI-compatible `/v1/chat/completions` endpoint that runs
Surya 2.5 works, such as `llama-server` or vLLM. Page images are sent to it. Keys are only
sent over HTTPS, or to this computer.
