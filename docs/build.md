# Building and releasing

## The CLI

CMake 3.21 or later, and Xcode (macOS) or Visual Studio 2022 (Windows). The first build
downloads llama.cpp at the pinned commit and checks its SHA-256.

```sh
python3 scripts/build_cli.py --target macos-arm64    # or macos-x64, windows-x64
```

Each target is built on its own kind of computer. The script also runs the unit tests and
the contract vectors in `tests/cli-contract.json`, and writes `build/<target>/`.

For quick work on everything but inference:

```sh
cmake -S cli -B build/fast -DSURYA_LOCAL_BACKEND=OFF
cmake --build build/fast --parallel && ctest --test-dir build/fast
```

## The component

```sh
python3 scripts/ci_config.py download-tool4d --root .
python3 scripts/ci_config.py assemble --root .
python3 scripts/compile_component.py --root . --tool4d .tools/tool4d.app/Contents/MacOS/tool4d
python3 scripts/package_component.py --root . --repository miyako/Surya --tag VERSION --unpack-test
```

`assemble` needs all three executables, built from the same commit. On one computer
only its own can be made, so the package is made by GitHub Actions.

## Releases

`release-policy.json` requires signatures on both platforms for every version. A
release fails rather than publish an unsigned executable.

| | |
| --- | --- |
| macOS | Developer ID signature with hardened runtime on the CLI and the compiled library; notarized and stapled DMG, from which the ZIP is made |
| Windows | Authenticode signature with timestamp on `surya-cli.exe`, by the central service [miyako/4d-windows-signing](https://github.com/miyako/4d-windows-signing) |

Preparation, once:

1. The six Apple secrets are set by the owner:
   [guide](../AGENTS.md#user-owned-credential-setup-and-reuse).
2. The Actions variable `FOURD_ENABLED` is `true`.
3. The workflows are on `main`, and the signing service accepts this repository: in
   `miyako/4d-windows-signing`, run **Enroll a component** with `miyako/Surya` and the
   stage `policy`, then merge the pull request it opens.
4. **Windows signing canary** succeeds. It signs a test build and publishes nothing.

For each release, run **Build** on `main` once. Its `mode` input accepts
`patch` (the default), `minor`, or `major`. The workflow reads the authoritative
root `Info.plist`, bumps both bundle versions and every synchronized version
surface, commits the prepared source, and uses the resulting prefix-free `x.y.z`
version as the tag. It builds and tests everything from that prepared commit,
signs, loads the final `Surya.zip` in 4D, and only then creates the tag and release.
The ZIP contains `Surya.4dbase/Contents/Info.plist` with both versions matching
the tag. There is no separate **Bump version** dispatch.

`DISPATCH_SHA`/`github.sha` identifies the original workflow run for artifact and
central-signing provenance; `RELEASE_SHA` identifies the prepared bump commit used
for native evidence, acceptance, signing proofs, and the tag. If the selected
branch moves, the run fails before bumping rather than rebasing or creating an
unintended extra version. A re-run uses the original dispatch SHA; if an earlier
attempt already pushed its prepared commit, the moved-branch guard stops the run
instead of bumping again. Inspect that commit and the release state before
authorizing recovery, and never delete, move, or overwrite an existing tag or
release to recover.

## The site

```sh
cd site && npm ci && npm run dev
```

It is built with Astro from `site/` and the documents in this folder. See
[site/README.md](../site/README.md).
