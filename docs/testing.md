# Tests

| Command | Covers |
| --- | --- |
| `python3 scripts/build_cli.py --target …` | Unit tests (`cli/tests`), then the vectors in `tests/cli-contract.json` |
| `python3 -m unittest discover -s tests` | The CLI from outside, and the build, signing and release scripts |
| `python3 scripts/test_4d.py --root . --tool4d …` | The API in a real 4D host, source or compiled |

None of them needs the model: recorded answers in `tests/host/Resources/fixtures` replace it
(`--backend fake`). The host test covers all of DESIGN.md §16.4, with paths that contain
Japanese, spaces and quotes.

## Comparison with upstream

`cli/tests/golden/upstream.jsonl` holds 145 cases produced by upstream's own Python code:
decoding, bounding boxes, tables, repetition checks. To make them again, or to compare many
random ones:

```sh
python cli/tests/golden/generate.py SURYA_CHECKOUT cases.jsonl --random 3000
```

A run of 27,428 comparisons gave the same result in 99.6% of them. The rest are malformed tags that
were cut in the middle of an attribute.

## What has been verified

For release 0.1.1:

| Check | Status |
| --- | --- |
| CLI on Apple silicon, Intel Mac and Windows x64: unit and contract tests, including PDF rendering | passed, on GitHub's computers |
| Q8 model with Metal: images, PDF, layout, block mode, Japanese, server, cancellation | passed, before the release |
| Q8 model on the CPU only (Apple silicon) | passed, slow |
| 4D 20.7 on Apple silicon, source, compiled and the published ZIP | passed |
| Developer ID signature, notarization, Authenticode signature | passed |
| Q8 model on Windows or on an Intel Mac | not run |
| BF16 model | not run |
| `http` backend with a real service | not run (tested with a scripted server) |
| 4D on Windows or on an Intel Mac, IDE, 4D Server, Dependency manager | not run |
