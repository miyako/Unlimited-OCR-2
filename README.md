# Unlimited-OCR-2

## Approved 4D component migration

- The root `Info.plist` is authoritative at `21.0.0`; its `CFBundleShortVersionString` and `CFBundleVersion` must match `template.json` and `package.json`.
- Release archives use `<name>.4dbase/Contents/`, including `Contents/Info.plist`, `Contents/Resources/`, `Contents/Libraries/`, and `Contents/<name>.4DZ`. Source component folders retain their original project layout.
- **Build** is the only release dispatch. Its `mode` input defaults to `patch`; the integrated bump job reads the plist, commits and pushes synchronized source, and preflight/build/publication use the resulting SHA and prefix-free tag. `bump-version.yml` is retired. Earlier text describing a separate Bump workflow or an old package layout is superseded by this contract.


A 4D component (`cs.UnlimitedOCR2.OCR`) and standalone CLI (`unlimitedocr2`) for
document OCR powered by the
[masc-it/unlimitedocr.c](https://github.com/masc-it/unlimitedocr.c) native
engine (vendored as a submodule) and the
[Baidu Unlimited-OCR](https://github.com/baidu/Unlimited-OCR) /
[Unlimited-OCR-2](https://github.com/baidu/Unlimited-OCR-2) models.

The CLI is a single self-contained executable per platform: the C++ engine
layer (image preprocessing, prompt construction, tokenization, layout parsing,
markdown conversion) is compiled in, the Rust `tokenizers` tokenizer is linked
statically, and the upstream inference engine is linked statically. On macOS
the Metal backend performs GPU inference; on Windows the CPU reference
backend is diagnostic only — real inference requires macOS today.

## Layout

```
cli/                     C++17 CLI: JSONL protocol, commands, document runner
engine/
  include|src/           C++ engine: tokenizer shim, image, frontend, layout,
                         markdown, model manifests, RAII engine bridge
  tokenizer/             Rust staticlib (HF tokenizers C ABI)
  upstream/              masc-it/unlimitedocr.c submodule (C ABI + Metal)
  third_party/           stb_image, nlohmann/json (vendored headers)
component/Unlimited-OCR-2/ 4D component: OCR class + generic _CLI/_Process
models/manifests/        model compatibility manifests (.uocr + tokenizer)
tests/                   CLI contract vectors, Python host-contract tests,
                         real tool4d host fixture
DESIGN.md                original component specification
AGENTS.md                agent implementation/acceptance playbook
```

## CLI

```
unlimitedocr2 --version
unlimitedocr2 --help
unlimitedocr2 inspect --model-manifest PATH
unlimitedocr2 parse (--request PATH | --image PATH) --model PATH --tokenizer PATH [options]
unlimitedocr2 parse-pages --request PATH --model PATH --tokenizer PATH [options]
unlimitedocr2 batch --input PATH --output PATH --model PATH --tokenizer PATH [options]
```

All commands speak protocol version 1: exactly one JSON object per stream,
UTF-8, LF on both systems:

| Invocation | Status / stdout / stderr |
| --- | --- |
| `unlimitedocr2 --version` | 0 / `{"protocol":1,"version":"21.0.1"}` + LF / empty |
| `unlimitedocr2 --help` | 0 / usage text / empty |
| `unlimitedocr2 parse` (missing `--request`/`--image`) | 1 / empty / `{"protocol":1,"error":{"code":"invalid_arguments",...}}` + LF |
| Unknown command or invalid option value | 1 / empty / `{"protocol":1,"error":{"code":"invalid_arguments",...}}` + LF |

`parse` handles a single image or a JSONL request on stdin/file;
`parse-pages`/`batch` drive ordered multi-page documents; `inspect` reports
model compatibility metadata without loading weights. All processing commands
emit a versioned JSONL event stream (`request_started`, `page_completed`,
`document_completed`, `request_completed`, `error`) on stdout; diagnostics go
to stderr. Exit codes follow `DESIGN.md` §5.7 (0 ok, 1 CLI error, 2 invalid
request, 3 model, 4 tokenizer, 5 image, 6 inference, …).

Model weights are **not** bundled. See [MODELS.md](MODELS.md) for downloading
and converting Hugging Face checkpoints into `.uocr` files, and
`models/manifests/` for the pinned compatibility manifests.

## 4D component

Install `dist/Unlimited-OCR-2.zip` through the 4D Dependency manager (or drop the
unpacked `.4dbase` into a host project's `Components/` folder). The component
ships `unlimitedocr2` for macOS (universal) and Windows x64 under
`Resources/bin/`.

```4d
var $tool : cs.UnlimitedOCR2.OCR
$tool:=cs.UnlimitedOCR2.OCR.new()   // macOS; pass "Windows-x64" on Windows
$result:=$tool.recognize("/documents/page-001.png";
                         "/models/unlimited-ocr-v2-mixed-q4.uocr";
                         "/models/tokenizer-v2")
If ($result.ok)
  // $result.value.document.raw_text / .markdown / .pages_completed
End if
```

`recognize(imagePath; modelPath; tokenizerPath)` runs `parse --image` and
decodes the JSONL stream into `{status, document, events}`.
`inspect(manifestPath)` decodes model metadata; `version()` returns the CLI
version. See `component/Unlimited-OCR-2/Documentation/Classes/OCR.md`.

## Build

Prerequisites: CMake ≥ 3.24, a C++17 compiler, Rust (cargo) for the tokenizer
staticlib, and Python 3 for the scripts.

```sh
python3 scripts/build_cli.py --target macos-arm64     # native target only
```

`build_cli.py` supports `--cross` for Go only; C++ foreign targets are built
per-arch (see `.github/workflows/ci.yml`, which builds macos-x64 on an Intel
runner, macos-arm64 on Apple Silicon and windows-x64 on windows-2022). The
component's `Resources/bin/` is staged by `scripts/ci_config.py assemble`,
which lipo-combines the two macOS slices into the required universal Mach-O.

## Test

```sh
python3 -m unittest discover -s tests -v      # unit + contract tests
python3 scripts/compile_component.py --tool4d /path/to/tool4d
python3 -c "import sys; sys.path.insert(0,'scripts'); from test_4d import test_4d; from pathlib import Path; test_4d(Path('.').resolve(), '/path/to/tool4d')"
python3 scripts/package_component.py          # dist/Unlimited-OCR-2.zip
```

`tests/cli-contract.json` holds deterministic CLI vectors;
`tests/host/contract.json` + `tests/host/` is the real-4D host contract
(feature cases plus generic `_CLI`/`_Process` execution checks).

## Release

Component versions are **prefix-free** SemVer matching `template.json.version`
(`0.1.0`, no `v` prefix — `v0.1.0` is rejected). The `Build` workflow (manual
dispatch on `main`) builds all three native CLIs, signs them (Apple
notarization / Windows Authenticode, gated by `release-policy.json`), compiles
the component with tool4d, packages `Unlimited-OCR-2.zip`, signs/notarizes it and
publishes the release. See `AGENTS.md` for the full acceptance playbook and
signing-secret setup.

For host projects, `dependencies.json` pins the component without a `v` prefix:

```json
{"Unlimited-OCR-2": {"github": "miyako/Unlimited-OCR-2", "tag": "21.0.0"}}
```

Follow 4D dependencies keep their own numbering: LTS versions look like
`20.2.3` and R-release tags like `20R3.2` — see the official
[Follow 4D version guide](https://blog.4d.com/follow-4d-version-a-smarter-way-to-manage-your-dependencies/).
Component tags stay prefix-free alongside them.

Signing secrets are user-owned: see
[AGENTS.md](AGENTS.md#user-owned-credential-setup-and-reuse) and run the bundled
`python3 scripts/set-release-secrets.sh OWNER/REPO` helper in your own terminal.

The checked-in workflows are validated against the enforced
`workflow-contract.json` profile before every release action:

```sh
python3 -m pip install -r tooling/requirements-workflow.txt
python3 scripts/workflow_contract.py --root .
```

## License

MIT (see `LICENSE`). Upstream engine `masc-it/unlimitedocr.c` and the
Unlimited-OCR model weights carry their own licenses; runtime notices are
collected under `component/Unlimited-OCR-2/Resources/licenses/` at packaging
time.
