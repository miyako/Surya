<img src="assets/logo.png" width="96" alt="">

# Surya for 4D

Offline document OCR for 4D: text, layout, tables and formulas from images and
PDFs, with the [Surya 2.5](https://huggingface.co/datalab-to/surya-ocr-2.5-gguf)
vision model. A 4D component with a self-contained native CLI. No Python, no
service, and no document leaves the computer.

**[Feature site and documentation](https://miyako.github.io/Surya/)** ·
[API reference](component/Surya/Documentation/Classes/Surya.md)

```4d
var $surya : cs.Surya.Surya
var $result : Object
$surya:=cs.Surya.Surya.new()
$result:=$surya.ocrFile(File("/PACKAGE/invoice.pdf"); New object("format"; "markdown"))
If ($result.ok)
	TEXT TO DOCUMENT("invoice.md"; $result.value.content)
End if
```

* **Documents**: PDF (also encrypted), PNG, JPEG, TIFF, BMP, WebP; from a File, Blob or stream.
* **Results**: JSON with positions, reading order and labels; plain text; Markdown; HTML with merged table cells.
* **Ways to run**: one call, a batch or folder, asynchronous jobs with a callback, or a persistent local server that keeps the model loaded.
* **GPU** on macOS through Metal. The Windows build uses the CPU.
* **Structured errors**: every call returns `{ok; value}` or `{ok; error}`.

## Before you use it: the model's license

The component is MIT. **The model is not**, and is not included. It has a modified
AI Pubs OpenRAIL-M license, which does not allow use by an organization that had
more than 5M USD in revenue last year, or has raised more than 5M USD in funding
(except for research and personal use), or that competes with Datalab, unless it has
an agreement with Datalab. It also has attribution and share-alike terms that cover
the output. Read [the license](https://huggingface.co/datalab-to/surya-ocr-2.5-gguf)
before you download the model; [docs/models.md](docs/models.md) has a summary.

## Requirements

| | |
| --- | --- |
| 4D | 20.7 LTS or later (tested with tool4d 20.7) |
| macOS | 12 or later, Apple silicon or Intel (one universal executable) |
| Windows | 10 or later, x64 |
| Disk and memory | 0.84 GB for the model; allow about 3 GB of free memory |

Speed depends on the GPU. On an Apple M5 Pro, a short page takes about half a
second and a full page a few seconds. **On the CPU alone the same short page took 46
seconds**, so plan Windows installations as background work, or use an
[external inference service](component/Surya/Documentation/Classes/Surya.md#external-inference-service).

## Install

In the host project, open **Design > Project Dependencies**, choose **Add > GitHub**
and enter `miyako/Surya`; or add it to `Project/Sources/dependencies.json` and
`environment4d.json`:

```json
{
  "version": 2100,
  "dependencies": {
    "Surya": {"github": "miyako/Surya", "tag": "21.0.0"}
  }
}
```

You can also copy `Surya.4dbase` from the release ZIP into the host's `Components` folder.

Release tags are prefix-free SemVer: `0.1.0`, not `v0.1.0`. They do not follow 4D's
own versions, so do not select **Follow 4D version**, which expects tags such as
`20.2.3` or `20R3.2`
([reference](https://blog.4d.com/follow-4d-version-a-smarter-way-to-manage-your-dependencies/)).

Then install the model, once per computer and user:

```4d
$result:=cs.Surya.Surya.new().fetchModel(New object("acceptLicense"; True))
```

## Examples

```4d
// A PDF, pages 1 to 3
$result:=$surya.ocrFile($pdf; New object("pages"; "1-3"))

// A document stored in a record
$result:=$surya.ocrBlob([Scan]Image; "scan.tif"; New object("format"; "text"))

// The tables of a page, as HTML with merged cells
$tables:=$result.value.pages[0].blocks.query("label = :1"; "Table").extract("html")

// Where things are, without reading them
$result:=$surya.layoutFile($file)

// A folder; the model is loaded once
$result:=$surya.convertFolder($folder; New object("format"; "markdown"; "outputFolder"; $target))

// In the background
$job:=$surya.convertAsync($file; Null; Formula(OnOcrDone($1)))

// Keep the model in memory (On Startup), and stop everything (On Exit)
$surya.startServer()
$surya.terminate()

// Another computer does the inference
$surya:=cs.Surya.Surya.new(New object("backend"; "http"; "backendURL"; "https://ocr.example.com"; "apiKey"; $key))
```

## Command line

`surya-cli` is in the component's `Resources/bin` and works by itself.

| Command | Result |
| --- | --- |
| `surya-cli --version` | `{"protocol":1,"version":"21.0.0"}` |
| `surya-cli model fetch --accept-license` | Downloads and verifies the model |
| `surya-cli --input scan.pdf --format markdown` | Text on standard output |
| `surya-cli --request -` | One JSON request on standard input, one JSON response |
| `surya-cli --serve --stdio` | JSON lines, model kept in memory |
| `surya-cli --serve --http 127.0.0.1:8765` | Local HTTP server |

`surya-cli --help` lists every option; [docs/protocol.md](docs/protocol.md) specifies the
requests, responses and exit codes.

## Accuracy

Recognition is done by a language model. It reads most pages very well, but it can
misread similar characters, and it can leave something out without saying so. Check
amounts, names and identifiers before you rely on them. `complete`, `confidence`
and `warnings` in the result report the problems that can be detected.

## Documentation

| | |
| --- | --- |
| [Surya class](component/Surya/Documentation/Classes/Surya.md) | The 4D API |
| [docs/models.md](docs/models.md) | Models, folders, offline installation, license |
| [docs/protocol.md](docs/protocol.md) | CLI, JSON and HTTP protocol |
| [docs/architecture.md](docs/architecture.md) | How it works, and how it differs from upstream Surya |
| [docs/build.md](docs/build.md) | Building, signing and releasing |
| [docs/testing.md](docs/testing.md) | Tests, and what has been verified where |

## Development

```sh
python3 scripts/build_cli.py --target macos-arm64
python3 -m unittest discover -s tests -p test_cli.py
```

[AGENTS.md](AGENTS.md) is the implementation and acceptance playbook. The three
workflows (`build.yml`, `ci.yml` and the signing canary `windows-signing.yml`)
are fixed by `workflow-contract.json` and checked by
`python3 scripts/workflow_contract.py --root .` (install
`tooling/requirements-workflow.txt` first). The main-only **Build** dispatch
accepts `mode` (`patch` by default), bumps the root `Info.plist` and synchronized
version surfaces, and publishes the resulting prefix-free version after all
acceptance and signing gates. Releases are signed on both platforms;
the credentials are the repository owner's to set, with
`scripts/set-release-secrets.sh`: see
[the setup guide](AGENTS.md#user-owned-credential-setup-and-reuse).

## License

MIT for this repository. Third-party notices are in
[cli/licenses](cli/licenses/NOTICE.txt) and in the component's `Resources/licenses`.
Prompts and parsing rules are adapted from
[Surya](https://github.com/datalab-to/surya) (Apache-2.0). This project is not
affiliated with Datalab. The model has [its own license](#before-you-use-it-the-models-license).
