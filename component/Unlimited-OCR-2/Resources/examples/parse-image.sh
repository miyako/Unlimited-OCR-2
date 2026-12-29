#!/bin/sh
# Single-image parse example. Adjust model/tokenizer paths first.
unlimitedocr2 parse \
  --model /models/unlimited-ocr-v2-mixed-q4.uocr \
  --tokenizer /models/tokenizer-v2 \
  --image /documents/page-001.png \
  --profile base
