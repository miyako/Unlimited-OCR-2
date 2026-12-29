# Models

`unlimitedocr2` does not bundle model weights. It consumes converted `.uocr`
checkpoints plus a Hugging Face `tokenizer.json` directory. This document
records the pinned sources and the conversion procedure used for the shipped
manifests in `models/manifests/`.

## Pinned sources

| Manifest | Hugging Face repo | Revision | Profile | Output |
| --- | --- | --- | --- | --- |
| `unlimited-ocr-v1` | `baidu/Unlimited-OCR` | `07dea832e22aefee32ad281d4b80551282e1c168` | `fp16` | `unlimited-ocr-v1-fp16.uocr` |
| `unlimited-ocr-v2` | `baidu/Unlimited-OCR-2` | `c14071b549f4fcab10909f3c4acc6a2edb366947` | `mixed-q4` | `unlimited-ocr-v2-mixed-q4.uocr` |

Verify the SHA-256 of each `.uocr` against the manifest before use:

```
shasum -a 256 unlimited-ocr-v1-fp16.uocr   # 2b9baac7942c3862774f256e9131dbcba4d59596ea7ad5e9309a16c5bd2c5a6d
shasum -a 256 unlimited-ocr-v2-mixed-q4.uocr # cd4f3f99a18a045d225a35c98c7b7f91b82d8ebf77c444a6e99c6ee9472a47d7
```

## Download

```sh
pip install -U "huggingface_hub[cli]"
hf download baidu/Unlimited-OCR \
  --revision 07dea832e22aefee32ad281d4b80551282e1c168 \
  --local-dir models/hf/v1
hf download baidu/Unlimited-OCR-2 \
  --revision c14071b549f4fcab10909f3c4acc6a2edb366947 \
  --local-dir models/hf/v2
```

The tokenizer the CLI needs is the `tokenizer.json` (+ `tokenizer_config.json`)
inside each snapshot directory; pass that directory via `--tokenizer`.

## Convert to `.uocr`

The converter lives in the vendored engine at `engine/upstream/`. It needs
Python 3.12 with `numpy`, `safetensors`, `pillow` and `pyyaml` (a `uv venv`
works well):

```sh
uv venv --python 3.12 .tools/venv
. tools/venv/bin/activate   # or: source .tools/venv/bin/activate
uv pip install numpy safetensors pillow pyyaml
```

Then, with `PYTHONPATH=engine/upstream/src`:

```sh
python engine/upstream/tools/uocr-convert \
  --hf-dir models/hf/v1 --qprofile fp16 \
  --out models/uocr/unlimited-ocr-v1-fp16.uocr --overwrite \
  --relaxed-validation

python engine/upstream/tools/uocr-convert \
  --hf-dir models/hf/v2 --qprofile mixed-q4 \
  --out models/uocr/unlimited-ocr-v2-mixed-q4.uocr --overwrite \
  --relaxed-validation
```

`--relaxed-validation` is required because the published HF `config.json`
files declare `model_type: "unlimited_ocr"` while the converter expects
`"unlimited-ocr"`. Conversion takes several minutes and writes multi-GB
files; `--dry-run` plans without reading all weights, and
`--conversion-stats PATH` records per-tensor statistics.

## Using a model

```sh
unlimitedocr2 parse --image page.png \
  --model models/uocr/unlimited-ocr-v2-mixed-q4.uocr \
  --tokenizer models/hf/v2

unlimitedocr2 inspect --model-manifest models/manifests/unlimited-ocr-v2.json
```

Manifest `files.weights.filename`/`tokenizer.directory`/`configuration.filename`
are resolved relative to the manifest's own directory when the CLI loads it,
so keep `models/uocr/` and the tokenizer directories together or pass explicit
`--model`/`--tokenizer` paths.

## Licensing note

Model weights are not redistributed by this repository. Download them from
Hugging Face yourself and observe each model repository's license. See
`DESIGN.md` §14 for the redistribution requirements that apply before shipping
converted checkpoints.
