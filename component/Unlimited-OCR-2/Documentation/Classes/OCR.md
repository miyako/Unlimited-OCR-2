# OCR

`cs.UnlimitedOCR2.OCR.new({target : Text})` creates the document-OCR feature API
over the bundled `unlimitedocr2` CLI (Unlimited-OCR v1/v2, JSONL protocol).
The namespace is configured independently of the repository/component name.
Within the component, the class is `cs.OCR`.

`target` may be omitted on macOS (universal). On Windows, explicitly pass
`"Windows-x64"`. `"macOS-universal"` is also accepted on macOS. Other target
values produce `unsupported_architecture`; no processor-name heuristic is used.

Model weights are **not** bundled. Point `modelPath`/`tokenizerPath` at a
converted `.uocr` file and a tokenizer directory (see `MODELS.md` and
`Resources/manifests/`).

| Method | Result |
| --- | --- |
| `recognize(imagePath, modelPath, tokenizerPath : Text) : Object` | `parse --image` JSONL events decoded into `result.value` |
| `inspect(manifestPath : Text) : Object` | `inspect --model-manifest` model metadata decoded into `result.value` |
| `version() : Object` | `{"protocol":1,"version":"21.0.0"}` decoded into `result.value` |

All methods are synchronous, close stdin and enforce a 30-second process
timeout. Success is `{ok:true, stdout:Text, stderr:Text, exitCode:0, value:Object}`.

For `recognize`, `value` is `{status, document, events}` where `document` is the
`document_completed` event (`raw_text`, `markdown`, typed `blocks` with
normalized `[0,1]` bounding boxes, `statistics`) and `status` is the
`request_completed` status (`success`, `partial`, `failed`, `timeout`).
`ok` is true only for `status:"success"`; partial/failed reports surface as
`ok:false` with `error.code:"inference_error"` while retaining the decoded
payload in `value`.

For `inspect`, `value` is the manifest `model` object (`id`, `family`,
`quantization`, file paths, capabilities).

Failures have `ok:false` and `error:{code,message{,details}}`. Process results
retain stdout/stderr/exitCode when available; prelaunch failures have no exitCode.
Codes: `missing_executable`, `unsupported_platform`, `unsupported_architecture`,
`invalid_argument`, `launch_failed`, `process_error`, `process_terminated`,
`cli_error`, `invalid_protocol`, `inference_error`. Malformed JSON/required
field/version is not success. The protocol version must be numeric before
comparison with version 1; Boolean and Null versions are rejected without a
4D type-comparison error. Top-level Boolean, Null, numeric and Collection
payloads are rejected before field access. JSONL event lines that are not
protocol-1 JSON objects fail with `invalid_protocol`. Unexpected system errors
are captured narrowly with diagnostic details.

```4d
var $tool : cs.UnlimitedOCR2.OCR
var $target : Text
$target:="macOS-universal"
If (Is Windows)
  $target:="Windows-x64"
End if
$tool:=cs.UnlimitedOCR2.OCR.new($target)
$result:=$tool.recognize("/documents/invoice/page-001.png";
                         "/models/unlimited-ocr-v2-mixed-q4.uocr";
                         "/models/tokenizer-v2")
If ($result.ok)
  // $result.value.document.raw_text / .markdown / .pages_completed
Else
  ALERT($result.error.code+": "+$result.error.message)
End if
```

`_decode`, `_decodeModel`, `_decodeEvents` and `_cli` are implementation
details; underscore names are not an access-control boundary in 4D.
