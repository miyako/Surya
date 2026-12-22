# Models

The component does not contain a model. It knows two builds of the same one, from
[datalab-to/surya-ocr-2.5-gguf](https://huggingface.co/datalab-to/surya-ocr-2.5-gguf)
at the pinned revision `bb8e8dc4ee1dd3609bf31b3f738d70589ffb7ec2`:

| Model | Download | Use |
| --- | --- | --- |
| `surya-2.5-q8` (default) | 0.84 GB | 8-bit weights |
| `surya-2.5-bf16` | 1.39 GB | Original precision |

File names, sizes and SHA-256 values are in
[cli/models/models-manifest.json](https://github.com/miyako/Surya/blob/main/cli/models/models-manifest.json).

## Install

From 4D:

```4d
$result:=cs.Surya.Surya.new().fetchModel(New object("acceptLicense"; True))
```

From a terminal:

```sh
surya-cli model fetch --accept-license
surya-cli model verify
```

The download goes to a temporary file, can be resumed, and is renamed only after its
size and SHA-256 are right. The model is otherwise never downloaded: recognition
without it returns `model_missing`.

| | Folder |
| --- | --- |
| macOS | `~/Library/Application Support/4D/surya-4d/models/` |
| Windows | `%LOCALAPPDATA%\4D\surya-4d\models\` |

`SURYA_MODELS_DIR`, `--models-dir` or the `modelsPath` option select another folder,
for example one that all users of a server can read.

## Computers without Internet access

Copy the model's folder (`surya-2.5-q8`, with its two `.gguf` files) from a computer that
has it into the models folder, then run `verifyModel()`.

Your own GGUF files can be used with `modelPath` and `mmprojPath`; their hashes are not
known, so they are not verified.

## License

The model's license is separate from the component's. This is a summary, not legal
advice; read the full text in the
[model repository](https://huggingface.co/datalab-to/surya-ocr-2.5-gguf).

- It is a modified AI Pubs OpenRAIL-M license.
- It does not permit use by you if your organization had more than 5M USD of gross
  revenue in the prior year, or has raised more than 5M USD of funding. Research and
  personal use are excepted.
- It does not permit use that competes with Datalab.
- You must credit Datalab, link to the model and pass the license on. Its share-alike
  clause also covers the output.
- Datalab sells licenses for other uses.

Your customers need to comply too, if your application uses the model. This is why the
component never downloads it without `acceptLicense`.
