# **Unlimited-OCR-2 for 4D — Developer Implementation Specification**

**Project:** `miyako/Unlimited-OCR-2`\
**Product:** Native, offline document OCR and parsing component for 4D\
**Implementation direction:** C++ CLI, bundled with a 4D project component\
**Primary inference targets:** Baidu Unlimited-OCR and Unlimited-OCR-2\
**Distribution:** macOS universal binaries and Windows x64\
**Interface:** JSONL-based process protocol with a namespaced 4D class API

## **1. Design objectives**

The project should follow the deployment and integration philosophy of `miyako/Unlimited-SVG`:

- A developer installs a normal 4D component.
- The component contains its own inference executable.
- Model weights are downloaded separately.
- No Python installation is required on the target machine.
- No shell scripts or PATH-dependent executable discovery.
- The 4D API uses `SystemWorker` to invoke the executable.
- All inputs and outputs use UTF-8.
- Errors are returned as structured objects rather than uncaught exceptions.
- The same public 4D API is retained across supported platforms.

There is one important architectural distinction: **Unlimited-OCR is not simply an image-to-text model.** It is a document-parsing system with page sequencing, image preprocessing, visual tokenization, long-document attention and structured output. The component must preserve those capabilities instead of reducing everything to a single OCR string.

The specification below separates mandatory first-release functionality from experimental model support. It also establishes explicit compatibility gates so that developers do not accidentally advertise an inference backend as production-ready before it passes real model tests.

## **2. Upstream implementation and technical baseline**

### **2.1 Primary repositories**

| Repository                                                                                 | Role                                    |
| ------------------------------------------------------------------------------------------ | --------------------------------------- |
| [baidu/Unlimited-OCR](https://github.com/baidu/Unlimited-OCR?utm_source=chatgpt.com)       | Upstream models and reference inference |
| [masc-it/unlimitedocr.c](https://github.com/masc-it/unlimitedocr.c?utm_source=chatgpt.com) | Native C/Metal inference implementation |
| [miyako/Unlimited-SVG](https://github.com/miyako/Unlimited-SVG?utm_source=chatgpt.com)     | 4D packaging and integration reference  |

The native C implementation is a particularly useful starting point. Its documented 0.7.0 release has experimental v2 multi-page support, Q4/Q8 quantization and bounded-window document streaming.

However, there is an important qualification:

**The native project does not currently provide a finished, cross-platform, Python-free CLI.**

Its Python frontend performs image preparation, prompt construction, tokenization and decoding. Its native library performs the inference work. The CMake project also identifies CUDA as a reserved, unimplemented backend.

The 4D implementation must therefore port or replace the frontend and build a genuine standalone executable. It must not simply package the existing Python package and claim to be self-contained.

The native implementation's documented limitations are:

- Unlimited-OCR v1: established native inference support.
- Unlimited-OCR-2: experimental native inference support.
- V2 multi-page: base mode only.
- V2 document continuation: approximate attention-state reuse, not full-history equivalence.
- V2 FP16 model inference: not qualified.
- CUDA: not implemented in the native C project.
- Current published native wheel: Apple Silicon, macOS 15+, rather than the cross-platform target required here.

These are implementation facts, not permanent product restrictions. They determine the acceptance gates for the first releases.

### **2.2 Implementation strategy**

Use the native C project as an upstream dependency, with a C++ application layer.

**Proposed source architecture**

**4D component**

4D classes and process adapter

**unlimitedocr2 CLI (C++)**

Argument parser, JSONL protocol, document orchestration

**Frontend**

Image preprocessing, tokenizer, prompt builder, decoder

**Native core**

Model, attention, memory, Metal execution

**C inference ABI**

Stable ownership and lifecycle boundary

The C inference ABI should be kept independent of the C++ CLI. This allows future alternative frontends, including Rust, without changing the 4D contract.

### **2.3 Frontend dependency decision**

The Python frontend currently relies on functionality that cannot simply be omitted:

| Function                    | Required native replacement      |
| --------------------------- | -------------------------------- |
| PIL image loading           | libjpeg-turbo, libpng, libwebp   |
| NumPy image tensors         | C++ image/tensor buffers         |
| Tokenization                | Compatible native tokenizer      |
| Prompt construction         | C++ implementation               |
| Model decoding              | Existing native C implementation |
| Output decoding             | Native tokenizer decoder         |
| YAML/resource configuration | Validated resource loader        |

The tokenizer is a critical compatibility boundary. It must use the upstream tokenizer assets and reproduce the expected token IDs exactly.

Recommended approach:

1. Investigate a pinned Hugging Face `tokenizers` native integration.
2. Prefer a static library with a stable C ABI.
3. Implement a small C++ adapter around its tokenizer interface.
4. Compare token IDs and decoded output against upstream Python.
5. Do not substitute a generic BPE tokenizer or approximate special-token handling.

If the tokenizer cannot be made self-contained, the standalone CLI must not be declared production-ready.

## **3. Product scope and release plan**

### **3.1 Supported functionality**

| Feature                      | 1.0                           | Later                    |
| ---------------------------- | ----------------------------- | ------------------------ |
| Single-page OCR              | Required                      |                          |
| Multiple image pages         | Required for qualified models |                          |
| Document-order preservation  | Required                      |                          |
| Raw model output             | Required                      |                          |
| Structured page/block output | Required                      |                          |
| Markdown conversion          | Required for v2               |                          |
| JSON result                  | Required                      |                          |
| Batch directory processing   | Required                      |                          |
| PDF rendering                | Conditional                   |                          |
| Bounded-window streaming     | Experimental v2               | Production qualification |
| GPU inference                | Metal                         | CUDA                     |
| CPU reference backend        | Diagnostic                    | Optimized production CPU |

### **3.2 Model compatibility matrix**

Initial production target

| Model            | Quantization | Single page                | Multi-page                 |
| ---------------- | ------------ | -------------------------- | -------------------------- |
| Unlimited-OCR v1 | FP16         | Required                   | Independent pages          |
| Unlimited-OCR v1 | Q8           | Required                   | Independent pages          |
| Unlimited-OCR v1 | Q4           | Required                   | Independent pages          |
| Unlimited-OCR-2  | Q4           | Experimental qualification | Experimental base mode     |
| Unlimited-OCR-2  | Q8           | Experimental qualification | Experimental qualification |
| Unlimited-OCR-2  | FP16         | Not qualified              | Not qualified              |

The v2 model must be explicitly selected. The engine must never silently substitute v1 when a v2 model is requested.

### **3.3 Release milestones**

- **M0 – Native engine integration:** establish source pins, tokenizer compatibility, model loading and image preprocessing.
- **M1 – Standalone CLI:** single-page inference, JSONL protocol, errors and manifests.
- **M2 – 4D component:** class API, process adapter, compiled host tests.
- **M3 – Multi-page support:** ordered image collections and structured page output.
- **M4 – Document streaming:** v2 continuation, memory admission and recovery.
- **M5 – Cross-platform:** universal macOS and Windows x64 qualification.
- **M6 – Release:** reproducible builds, licensing, package validation and signed Windows artifacts where configured.

A milestone is complete only when its acceptance tests pass on the actual target hardware and host.

## **4. Repository structure**

The new repository should follow the structural conventions of Unlimited-SVG while introducing document-specific layers.

```
Unlimited-OCR-2/
│
├── README.md
├── AGENTS.md
├── LICENSE
├── template.json
├── package.json
├── CMakePresets.json
│
├── cli/
│   ├── CMakeLists.txt
│   ├── src/
│   │   ├── main.cpp
│   │   ├── arguments.cpp
│   │   ├── jsonl_protocol.cpp
│   │   ├── request.cpp
│   │   ├── response.cpp
│   │   ├── error.cpp
│   │   ├── manifest.cpp
│   │   └── document_runner.cpp
│   └── include/
│
├── engine/
│   ├── CMakeLists.txt
│   ├── upstream/
│   ├── frontend/
│   │   ├── image_loader.cpp
│   │   ├── image_preprocessor.cpp
│   │   ├── tokenizer.cpp
│   │   ├── prompt_builder.cpp
│   │   ├── output_decoder.cpp
│   │   └── layout_parser.cpp
│   ├── runtime/
│   │   ├── engine.cpp
│   │   ├── model.cpp
│   │   ├── session.cpp
│   │   ├── memory_budget.cpp
│   │   └── document_stream.cpp
│   └── include/
│       └── unlimitedocr/
│
├── models/
│   ├── manifests/
│   │   ├── unlimited-ocr-v1.json
│   │   └── unlimited-ocr-v2.json
│   └── policies/
│
├── component/
│   └── Unlimited-OCR-2/
│       ├── Project/
│       ├── Documentation/
│       ├── Resources/
│       │   ├── bin/
│       │   ├── licenses/
│       │   └── models/
│       └── manifest.json
│
├── examples/
│   ├── single-image/
│   ├── multi-page/
│   └── batch/
│
├── tests/
│   ├── fixtures/
│   ├── native/
│   ├── cli/
│   ├── protocol/
│   ├── model/
│   ├── host/
│   ├── cli-contract.json
│   └── host/
│       └── contract.json
│
├── scripts/
│   ├── doctor.py
│   ├── build_cli.py
│   ├── accept_local.py
│   └── ...
│
└── .github/
    └── workflows/
```

The upstream native engine must be pinned as a Git submodule or equivalent immutable source dependency. Do not copy arbitrary upstream source files into the project without preserving provenance and license notices.

## **5. CLI specification**

### **5.1 Executable identity**

| Property           | Contract                      |
| ------------------ | ----------------------------- |
| Executable         | `unlimitedocr2`               |
| Windows executable | `unlimitedocr2.exe`           |
| Language           | C++17 minimum                 |
| Encoding           | UTF-8                         |
| Protocol           | JSON Lines (NDJSON)           |
| Standard output    | JSONL events only             |
| Standard error     | Diagnostics and progress      |
| Exit status        | Process-level success/failure |
| Model download     | Never performed by CLI        |
| Shell              | Never required                |
| Network            | Not required for inference    |

The CLI must work independently of 4D.

### **5.2 Command-line grammar**

The executable supports these commands:

```
unlimitedocr2 --version

unlimitedocr2 --help

unlimitedocr2 inspect
    --model-manifest PATH

unlimitedocr2 parse
    --model PATH
    --tokenizer PATH
    --request PATH
    [--backend metal|cpu|auto]
    [--threads INTEGER]
    [--ngl INTEGER]
    [--timeout INTEGER]
    [--output PATH]
    [--result-format jsonl|json]
    [--log-level error|warn|info|debug]

unlimitedocr2 parse
    --model PATH
    --tokenizer PATH
    --image PATH
    [--profile base|gundam]
    [--max-tokens INTEGER]

unlimitedocr2 parse-pages
    --model PATH
    --tokenizer PATH
    --request PATH
    [--backend metal|cpu|auto]
    [--window-pages INTEGER]
    [--max-page-tokens INTEGER]
    [--max-output-tokens INTEGER]
    [--memory-budget INTEGER]
    [--timeout INTEGER]

unlimitedocr2 batch
    --model PATH
    --tokenizer PATH
    --input PATH
    --output PATH
    [--recursive]
    [--backend metal|cpu|auto]
    [--jobs INTEGER]
```

`PATH` is a filesystem path, not a URL.

`--request` is the preferred interface for all document-processing operations. The `--image` form is a convenience interface for single-image processing.

### **5.3 Global arguments**

| Argument          | Type    | Default | Contract                              |
| ----------------- | ------- | ------- | ------------------------------------- |
| `--version`       | Flag    |         | Print version and build information   |
| `--help`          | Flag    |         | Print complete usage                  |
| `--log-level`     | Enum    | `warn`  | Diagnostic verbosity                  |
| `--timeout`       | Integer | `1800`  | Maximum operation duration in seconds |
| `--backend`       | Enum    | `auto`  | Execution backend                     |
| `--threads`       | Integer | `0`     | 0 means engine-selected               |
| `--output`        | Path    | stdout  | Optional result destination           |
| `--result-format` | Enum    | `jsonl` | Result serialization                  |

### **5.4 Model arguments**

| Argument           | Type | Required | Meaning                      |
| ------------------ | ---- | -------- | ---------------------------- |
| `--model`          | Path | Yes      | Model weights                |
| `--tokenizer`      | Path | Yes      | Tokenizer resource directory |
| `--model-manifest` | Path | No       | Model compatibility manifest |
| `--quantization`   | Enum | No       | `fp16`, `q8`, `q4`           |
| `--profile`        | Enum | No       | `base` or `gundam`           |

The quantization parameter must agree with the model manifest. The CLI must not assume that a filename alone proves the model's architecture or quantization.

### **5.5 Document-processing arguments**

| Argument              | Type    | Default | Meaning                                                  |
| --------------------- | ------- | ------- | -------------------------------------------------------- |
| `--window-pages`      | Integer | 1       | Number of pages per streaming window                     |
| `--max-page-tokens`   | Integer | 20000   | Per-page generation limit                                |
| `--max-output-tokens` | Integer | 0       | Total document output limit; 0 means unlimited           |
| `--memory-budget`     | Integer | 0       | Native working-memory budget in bytes; 0 means automatic |
| `--max-pages`         | Integer | 0       | Maximum pages; 0 means all                               |
| `--dpi`               | Integer | 300     | PDF rendering resolution when enabled                    |
| `--jobs`              | Integer | 1       | Number of independent documents processed concurrently   |

The memory budget must be described as a native working-memory admission limit, not a guarantee on total process RSS or GPU memory.

### **5.6 Argument validation**

The CLI must reject:

- Missing required arguments.
- Unknown arguments.
- Duplicate singleton arguments.
- Invalid enum values.
- Integer overflow.
- Zero or negative values where prohibited.
- Missing or unreadable files.
- Unsupported image formats.
- Model/tokenizer incompatibility.
- Unsupported backend/model combinations.
- Invalid request schemas.
- Inconsistent page numbering.
- Requests exceeding configured resource limits.

Validation failures must occur before model initialization whenever possible.

### **5.7 Exit codes**

| Code | Symbol            | Meaning                                 |
| ---- | ----------------- | --------------------------------------- |
| 0    | `OK`              | Successful operation                    |
| 1    | `CLI_ERROR`       | Invalid CLI arguments                   |
| 2    | `INVALID_REQUEST` | Invalid JSONL request                   |
| 3    | `MODEL_ERROR`     | Model loading or compatibility failure  |
| 4    | `TOKENIZER_ERROR` | Tokenizer failure                       |
| 5    | `IMAGE_ERROR`     | Image decoding or preprocessing failure |
| 6    | `INFERENCE_ERROR` | Inference failure                       |
| 7    | `RESOURCE_ERROR`  | Memory or resource limit                |
| 8    | `TIMEOUT`         | Operation timed out                     |
| 9    | `OUTPUT_ERROR`    | Result serialization or writing failure |
| 10   | `UNSUPPORTED`     | Unsupported feature/backend             |
| 11   | `INTERNAL_ERROR`  | Unexpected internal failure             |

The process exit code is authoritative for the overall invocation. Individual JSONL error events describe the operation and, where possible, its affected document or page.

## **6. JSONL protocol**

### **6.1 Protocol principles**

The protocol must support:

- Single images.
- Ordered page collections.
- Multi-document batch jobs.
- Progress reporting.
- Structured results.
- Partial results.
- Cancellation and timeout reporting.
- Machine-readable errors.

Each JSONL record is one independent UTF-8 JSON object followed by LF (`0A`).

CRLF input may be accepted on Windows.

Blank lines are invalid inside a request file. A UTF-8 BOM must be rejected.

The protocol version is independent of the CLI and component version.

Current protocol version: `1`.

### **6.2 Request schema**

A complete request contains one JSON object.

```
{
  "protocol": 1,
  "request_id": "b5c23e5a-8d7f-4b17-9a15-8f9e11f0d001",
  "operation": "parse",
  "model": {
    "id": "unlimited-ocr-v2",
    "path": "/models/unlimited-ocr-v2-q4.gguf",
    "tokenizer": "/models/tokenizer"
  },
  "options": {
    "profile": "base",
    "max_page_tokens": 20000,
    "max_output_tokens": 0,
    "window_pages": 1,
    "memory_budget_bytes": 0,
    "temperature": 0.0
  },
  "documents": [
    {
      "document_id": "invoice-001",
      "pages": [
        {
          "page_number": 1,
          "image": "/documents/invoice-001/page-001.png"
        },
        {
          "page_number": 2,
          "image": "/documents/invoice-001/page-002.png"
        }
      ]
    }
  ]
}
```

### **6.3 Request field definitions**

| Field                     | Type    | Required |
| ------------------------- | ------- | -------- |
| `protocol`                | Integer | Yes      |
| `request_id`              | String  | Yes      |
| `operation`               | String  | Yes      |
| `model.id`                | String  | Yes      |
| `model.path`              | String  | Yes      |
| `model.tokenizer`         | String  | Yes      |
| `options`                 | Object  | No       |
| `documents`               | Array   | Yes      |
| `documents[].document_id` | String  | Yes      |
| `documents[].pages`       | Array   | Yes      |
| `pages[].page_number`     | Integer | Yes      |
| `pages[].image`           | String  | Yes      |

`request_id` must be a valid UUID. Document IDs must be nonempty and unique within a request. Page numbers start at 1 and must be strictly increasing.

### **6.4 Supported operations**

| Operation      | Input              | Behavior                         |
| -------------- | ------------------ | -------------------------------- |
| `parse`        | One document       | Single or multi-page parsing     |
| `batch`        | Multiple documents | Independent document parsing     |
| `parse_pages`  | Ordered pages      | Explicit multi-page inference    |
| `stream_pages` | Ordered pages      | Bounded-window streaming         |
| `inspect`      | Model manifest     | Model metadata without inference |

For v1, `stream_pages` is unsupported. For v2, it requires a qualified native streaming implementation.

### **6.5 Event schema**

The CLI emits events in this order:

1. `request_started`
2. `model_loaded`
3. `document_started`
4. `page_started`
5. `page_completed`
6. `document_completed`
7. `request_completed`

A document may emit multiple page events. A failed request may emit an error instead of the expected completion event.

Every event contains:

```
{
  "protocol": 1,
  "request_id": "b5c23e5a-8d7f-4b17-9a15-8f9e11f0d001",
  "event": "document_started",
  "sequence": 3,
  "timestamp": "2026-12-21T12:00:00.000Z"
}
```

`sequence` begins at 1 and increases monotonically for each request.

### **6.6 Page completion event**

```
{
  "protocol": 1,
  "request_id": "b5c23e5a-8d7f-4b17-9a15-8f9e11f0d001",
  "event": "page_completed",
  "sequence": 5,
  "document_id": "invoice-001",
  "page_number": 1,
  "status": "success",
  "raw_text": "<PAGE><BLOCK>title<LEVEL1>[10,10,900,100]<FORK>Invoice",
  "blocks": [
    {
      "kind": "title",
      "label": "title",
      "heading_level": 1,
      "bbox": [0.01, 0.01, 0.90, 0.10],
      "content": "Invoice",
      "merge_previous": false
    }
  ],
  "statistics": {
    "prompt_tokens": 512,
    "completion_tokens": 120,
    "elapsed_ms": 4200
  }
}
```

The normalized bounding box is page-relative, top-left-origin, with values in the interval [0,1].

The raw output must be preserved without normalization or Markdown conversion.

### **6.7 Document completion event**

```
{
  "protocol": 1,
  "request_id": "b5c23e5a-8d7f-4b17-9a15-8f9e11f0d001",
  "event": "document_completed",
  "sequence": 8,
  "document_id": "invoice-001",
  "status": "success",
  "raw_text": "<PAGE>...",
  "markdown": "# Invoice\n",
  "pages_completed": 2,
  "pages_failed": 0,
  "statistics": {
    "prompt_tokens": 1024,
    "completion_tokens": 350,
    "elapsed_ms": 8900
  }
}
```

`raw_text` is the complete original model output. `markdown` is a derived representation.

### **6.8 Error event**

```
{
  "protocol": 1,
  "request_id": "b5c23e5a-8d7f-4b17-9a15-8f9e11f0d001",
  "event": "error",
  "sequence": 6,
  "document_id": "invoice-001",
  "page_number": 2,
  "error": {
    "code": "IMAGE_ERROR",
    "message": "Unable to decode input image",
    "details": {
      "path": "/documents/invoice-001/page-002.png"
    },
    "retryable": false
  }
}
```

Error messages must be UTF-8 and must never include secrets or environment credentials.

### **6.9 Request completion event**

```
{
  "protocol": 1,
  "request_id": "b5c23e5a-8d7f-4b17-9a15-8f9e11f0d001",
  "event": "request_completed",
  "sequence": 9,
  "status": "success",
  "documents_completed": 1,
  "documents_failed": 0,
  "elapsed_ms": 9100
}
```

Permitted overall statuses:

- `success`
- `partial`
- `failed`
- `cancelled`
- `timeout`

A partial result is not equivalent to a successful complete document.

### **6.10 Raw model output and typed parsing**

The implementation must preserve three distinct representations:

| Representation | Purpose                              |
| -------------- | ------------------------------------ |
| `raw_text`     | Exact model output                   |
| `blocks`       | Typed document layout representation |
| `markdown`     | Human-readable derived document      |

The parser must not silently discard unknown labels, heading levels, page boundaries, or merge markers.

V2 raw layout syntax must be interpreted according to the upstream format. In particular:

- `<PAGE>` identifies page boundaries.
- `<BLOCK>` starts a layout block.
- `<FORK>` separates block metadata and content.
- `<LEVELn>` identifies heading level.
- `<MERGE>` indicates a relationship to preceding content.
- `cross_` and `append_` prefixes indicate cross-page or continuation semantics.

The first parser implementation should follow the upstream `process_unlimitedOCR2.py` behavior. It must not invent new merging rules.

### **6.11 Structured document schema**

The normalized output should use:

```
{
  "schema": 1,
  "document_id": "invoice-001",
  "model": "unlimited-ocr-v2",
  "pages": [
    {
      "page_number": 1,
      "blocks": [
        {
          "kind": "title",
          "label": "title",
          "heading_level": 1,
          "bbox": [0.01, 0.01, 0.90, 0.10],
          "content": "Invoice",
          "merge_previous": false
        }
      ]
    }
  ]
}
```

Block properties:

| Property         | Type            | Meaning                  |
| ---------------- | --------------- | ------------------------ |
| `kind`           | String          | Normalized category      |
| `label`          | String          | Original upstream label  |
| `heading_level`  | Integer or null | Heading hierarchy        |
| `bbox`           | Array or null   | Normalized coordinates   |
| `content`        | String          | Original block content   |
| `merge_previous` | Boolean         | Same-page merge relation |

Unknown labels must be retained verbatim in `label`. `kind` may be `unknown`.

## **7. C++ public interfaces**

The native library must expose a stable C ABI. The C++ CLI must consume that ABI through a small adapter.

### **7.1 Core namespaces**

```
namespace unlimitedocr {

namespace model {}
namespace image {}
namespace inference {}
namespace document {}
namespace protocol {}
namespace errors {}

}
```

### **7.2 Error interface**

```
#pragma once

#include <cstdint>
#include <string>
#include <optional>

namespace unlimitedocr {

enum class ErrorCode : std::uint32_t {
    Ok = 0,
    InvalidArgument,
    InvalidRequest,
    ModelLoadFailed,
    TokenizerFailed,
    ImageDecodeFailed,
    PreprocessingFailed,
    InferenceFailed,
    OutOfMemory,
    Timeout,
    Cancelled,
    UnsupportedBackend,
    UnsupportedModel,
    InvalidOutput,
    IoError,
    InternalError
};

struct Error {
    ErrorCode code = ErrorCode::Ok;
    std::string message;
    std::string details;
    bool retryable = false;

    explicit operator bool() const noexcept {
        return code != ErrorCode::Ok;
    }
};

}
```

All public methods must return a result or error object. Exceptions may be used internally, but no exception may cross the C ABI.

### **7.3 Result template**

```
#pragma once

#include <optional>
#include "error.hpp"

namespace unlimitedocr {

template<typename T>
struct Result {
    std::optional<T> value;
    Error error;

    bool ok() const noexcept {
        return value.has_value() && !error;
    }

    static Result success(T result) {
        return {std::move(result), {}};
    }

    static Result failure(Error e) {
        return {std::nullopt, std::move(e)};
    }
};

}
```

### **7.4 Model specification**

```
#pragma once

#include <string>
#include <filesystem>

namespace unlimitedocr::model {

enum class ModelFamily {
    UnlimitedOCRV1,
    UnlimitedOCRV2
};

enum class Quantization {
    FP16,
    Q8,
    Q4
};

enum class Profile {
    Base,
    Gundam
};

struct ModelManifest {
    std::string id;
    std::string version;
    ModelFamily family;
    Quantization quantization;

    std::filesystem::path weights;
    std::filesystem::path tokenizer;
    std::filesystem::path configuration;

    std::string upstream_repository;
    std::string upstream_revision;
    std::string sha256;

    bool supports_single_page;
    bool supports_multi_page;
    bool supports_streaming;
};

}
```

### **7.5 Image interface**

```
#pragma once

#include <cstdint>
#include <vector>
#include <filesystem>

namespace unlimitedocr::image {

struct ImageSize {
    std::uint32_t width;
    std::uint32_t height;
};

enum class PixelFormat {
    RGB8,
    RGBA8,
    RGB16F,
    RGB32F
};

struct Image {
    ImageSize size;
    PixelFormat format;
    std::vector<std::uint8_t> pixels;
    std::uint64_t stride;
};

class ImageLoader {
public:
    Result<Image> load(
        const std::filesystem::path& path
    ) const;

    Result<Image> decode(
        const std::uint8_t* data,
        std::size_t size,
        const std::string& mime_type
    ) const;
};

}
```

The actual tensor representation must be compatible with the upstream native engine. Do not assume that an RGB8 image is a valid direct input to its vision kernels.

### **7.6 Tokenizer interface**

```
#pragma once

#include <string>
#include <vector>
#include <cstdint>

namespace unlimitedocr::inference {

using TokenId = std::uint32_t;

class Tokenizer {
public:
    virtual ~Tokenizer() = default;

    virtual Result<std::vector<TokenId>> encode(
        const std::string& text
    ) = 0;

    virtual Result<std::string> decode(
        const std::vector<TokenId>& tokens,
        bool skip_special_tokens
    ) = 0;

    virtual Result<TokenId> special_token(
        const std::string& name
    ) = 0;
};

}
```

The implementation must support all required special tokens and reproduce upstream token IDs exactly.

### **7.7 Engine interface**

```
#pragma once

#include <memory>

namespace unlimitedocr::inference {

struct EngineOptions {
    model::ModelManifest model;

    Backend backend;
    model::Profile profile;

    std::uint32_t threads;
    std::uint32_t max_prompt_tokens;
    std::uint32_t max_generation_tokens;

    std::uint64_t memory_budget_bytes;
    bool warmup;
};

struct GenerationOptions {
    std::uint32_t max_tokens;
    float temperature;
    bool skip_special_tokens;
};

struct GenerationResult {
    std::string raw_text;
    std::vector<TokenId> token_ids;

    std::uint64_t prompt_tokens;
    std::uint64_t completion_tokens;

    bool reached_eos;
    std::uint64_t elapsed_ms;
};

class Engine {
public:
    static Result<std::unique_ptr<Engine>> create(
        const EngineOptions& options
    );

    ~Engine();

    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    Result<GenerationResult> generate(
        const image::Image& image,
        const GenerationOptions& options
    );

    Result<void> close();

    bool is_open() const noexcept;
};

}
```

`Backend` must be defined as:

```
enum class Backend {
    Auto,
    CPU,
    Metal,
    CUDA
};
```

The CUDA enum is a future-facing contract. A CUDA request must return `UnsupportedBackend` until an actual CUDA implementation passes the backend acceptance suite.

### **7.8 Document interface**

```
#pragma once

#include <vector>
#include <string>

namespace unlimitedocr::document {

struct PageInput {
    std::uint32_t page_number;
    std::filesystem::path image;
};

struct DocumentInput {
    std::string document_id;
    std::vector<PageInput> pages;
};

struct BoundingBox {
    float x1;
    float y1;
    float x2;
    float y2;
};

struct Block {
    std::string kind;
    std::string label;

    std::optional<std::uint32_t> heading_level;
    std::optional<BoundingBox> bbox;

    std::string content;
    bool merge_previous = false;
};

struct Page {
    std::uint32_t page_number;
    std::vector<Block> blocks;
    std::string raw_text;
};

struct Document {
    std::string document_id;
    std::vector<Page> pages;

    std::string raw_text;
    std::string markdown;

    bool complete = false;
};

class Parser {
public:
    Result<Document> parse(
        const DocumentInput& input,
        inference::Engine& engine
    );

    Result<std::string> to_markdown(
        const Document& document
    );
};

}
```

### **7.9 Streaming interface**

```
namespace unlimitedocr::document {

struct StreamOptions {
    std::uint32_t window_pages = 1;
    std::uint32_t max_page_tokens = 20000;
    std::uint64_t max_output_tokens = 0;
    std::uint64_t memory_budget_bytes = 0;
};

struct StreamChunk {
    std::uint32_t first_page;
    std::uint32_t last_page;
    std::string raw_text;
    bool complete;
};

class DocumentStream {
public:
    static Result<std::unique_ptr<DocumentStream>> create(
        inference::Engine& engine,
        StreamOptions options
    );

    Result<StreamChunk> next(
        const image::Image& page
    );

    Result<void> finish();

    Result<void> cancel();

    ~DocumentStream();
};

}
```

This interface is a target contract, not a claim that the existing native implementation already exposes these exact C++ methods.

### **7.10 Threading and lifecycle**

- One engine instance serializes inference.
- Multiple independent engines may execute concurrently when memory permits.
- Image loading and preprocessing may execute independently of the engine lock.
- A document stream owns its engine session until completion or cancellation.
- Streaming must be consumed and closed on the thread that created it.
- Reentrant generation and engine closure during an active stream must fail explicitly.
- Closing an engine must wait for active inference or return a documented busy error.
- All GPU resources must be released before engine destruction.
- No global mutable inference state may be shared across independent engine instances unless explicitly synchronized.

## **8. C ABI contract**

The public C interface should be small and stable.

```
#ifndef UNLIMITEDOCR_H
#define UNLIMITEDOCR_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct uocr_engine uocr_engine;

typedef struct {
    int32_t code;
    char message[1024];
    char details[4096];
} uocr_error;

typedef struct {
    const char* model_path;
    const char* tokenizer_path;
    const char* backend;
    uint64_t memory_budget_bytes;
    uint32_t threads;
} uocr_options;

typedef struct {
    const uint8_t* data;
    size_t size;
    uint32_t width;
    uint32_t height;
    uint32_t pixel_format;
    uint64_t stride;
} uocr_image;

typedef struct {
    char* text;
    size_t text_size;
    uint32_t prompt_tokens;
    uint32_t completion_tokens;
    uint32_t reached_eos;
} uocr_result;

int32_t uocr_create(
    const uocr_options* options,
    uocr_engine** engine,
    uocr_error* error
);

int32_t uocr_generate(
    uocr_engine* engine,
    const uocr_image* image,
    uocr_result* result,
    uocr_error* error
);

void uocr_result_free(uocr_result* result);

void uocr_close(uocr_engine* engine);

const char* uocr_version(void);

#ifdef __cplusplus
}
#endif

#endif
```

Implementation requirements:

1. All structures must be ABI-versioned before release.
2. All public functions must validate pointers and sizes.
3. Memory allocated by the library must be freed by library-owned functions.
4. No C++ STL types may appear in the ABI.
5. Strings must be UTF-8.
6. Errors must remain valid until the next documented operation.
7. ABI-breaking changes require a major ABI version increment.
8. Document streaming must use a separate session handle, not hidden global state.

The ABI must be tested from both C and C++ applications.

## **9. CMake and static-linkage requirements**

### **9.1 Build requirements**

The build must produce a self-contained executable that can run on a clean supported machine without installing Python, Rust, CMake, a compiler or an external runtime.

CMake must support:

- C11 for the upstream C core.
- C++17 for the CLI and application layer.
- Objective-C/Objective-C++ where required by Metal.
- Static linkage of all redistributable user-space dependencies.
- Embedded Metal resources or a bundled, correctly located metallib.
- Reproducible source pinning.
- Separate Debug and Release configurations.
- Native architecture builds rather than unverified cross-compilation.

### **9.2 Build options**

Define these CMake options:

| Option                   | Default | Meaning                          |
| ------------------------ | ------- | -------------------------------- |
| `UOCR_BUILD_CLI`         | ON      | Build standalone executable      |
| `UOCR_BUILD_TESTS`       | ON      | Build native tests               |
| `UOCR_BUILD_SHARED`      | OFF     | Shared library, development only |
| `UOCR_ENABLE_METAL`      | AUTO    | Metal backend                    |
| `UOCR_ENABLE_CUDA`       | OFF     | Future CUDA backend              |
| `UOCR_ENABLE_CPU`        | ON      | CPU reference backend            |
| `UOCR_STATIC_RUNTIME`    | ON      | Static runtime where supported   |
| `UOCR_METAL_PRECOMPILE`  | ON      | Precompile Metal resources       |
| `UOCR_ENABLE_PROFILING`  | OFF     | Development profiling            |
| `UOCR_ENABLE_SANITIZERS` | OFF     | Development sanitizers           |

### **9.3 Target structure**

```
cmake_minimum_required(VERSION 3.24)

project(unlimitedocr2
    VERSION 0.1.0
    LANGUAGES C CXX
)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(UOCR_BUILD_CLI "Build CLI" ON)
option(UOCR_BUILD_TESTS "Build tests" ON)
option(UOCR_ENABLE_METAL "Enable Metal" ON)
option(UOCR_ENABLE_CUDA "Enable CUDA" OFF)
option(UOCR_ENABLE_CPU "Enable CPU" ON)

set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)

add_subdirectory(engine)

add_executable(unlimitedocr2
    cli/src/main.cpp
    cli/src/arguments.cpp
    cli/src/jsonl_protocol.cpp
    cli/src/request.cpp
    cli/src/response.cpp
    cli/src/document_runner.cpp
)

target_link_libraries(unlimitedocr2 PRIVATE
    uocr_frontend
    uocr_core
)

target_compile_features(unlimitedocr2 PRIVATE cxx_std_17)
```

This is the top-level skeleton. The final implementation must add the actual upstream targets, platform-specific framework dependencies, image codecs, tokenizer and JSON library.

### **9.4 Static-linkage policy**

The release executable must not depend on:

- Python shared libraries.
- PyTorch.
- Transformers.
- vLLM.
- SGLang.
- A separately installed Rust runtime.
- A separately installed image codec.
- OpenSSL or network libraries when no network functionality is required.
- A separately installed model-serving process.

Static linkage does not mean every operating-system framework must be statically linked. macOS system frameworks such as Metal, Foundation and MetalPerformanceShaders remain system dependencies.

On Windows:

```
set(CMAKE_MSVC_RUNTIME_LIBRARY
    "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)
```

The release executable should use `/MT` rather than `/MD`, subject to compatibility with all statically linked dependencies.

The build must verify the resulting executable's dependencies using platform inspection tools:

- macOS: `otool -L`
- Windows: PE dependency inspection
- Both: verify absence of unintended runtime dependencies.

### **9.5 Metal requirements**

Metal builds must:

1. Compile the native Metal implementation.
2. Precompile Metal shaders into a metallib.
3. Bundle the metallib inside the CLI or its private resource directory.
4. Resolve resources relative to the executable, never the working directory.
5. Verify the metallib checksum.
6. Fail clearly when the GPU or required API is unavailable.

Do not enable runtime shader compilation in release packages.

### **9.6 Platform matrix**

| Platform            | Target         | Release status                                            |
| ------------------- | -------------- | --------------------------------------------------------- |
| macOS Apple Silicon | arm64          | Primary                                                   |
| macOS Intel         | x86_64         | Required packaging target; backend qualification required |
| macOS universal     | arm64 + x86_64 | Required                                                  |
| Windows             | x64            | Required                                                  |
| Windows ARM64       | arm64          | Out of initial scope                                      |
| Linux               | x86_64         | Out of initial scope                                      |

The existing native C implementation is Metal-first and currently qualifies Apple Silicon. A universal binary must not be declared fully supported merely because both architectures compile.

For Intel, the CPU path must be independently qualified. For Windows, a separate compatible inference backend must be implemented or integrated. The Metal implementation cannot simply be compiled for Windows.

CUDA should be a separate future milestone. The presence of `CUDA` in an enum or CMake option does not constitute CUDA support.

### **9.7 Reproducibility**

Every build must emit:

```
{
  "component_version": "0.1.0",
  "cli_version": "0.1.0",
  "protocol_version": 1,
  "compiler": "AppleClang",
  "compiler_version": "recorded-at-build",
  "target": "macos-arm64",
  "upstream_commit": "pinned-commit",
  "dependencies": {},
  "binary_sha256": "generated-sha256"
}
```

Build assembly must reject:

- Missing manifests.
- Stale binaries.
- Unpinned upstream sources.
- Incorrect architecture.
- Unexpected dynamic dependencies.
- Mismatched component and CLI protocol versions.

## **10. Model manifests and distribution**

### **10.1 Model files are not distributed with the component**

The model weights are separate user-provided resources.

The component package contains:

- CLI binaries.
- Model manifest definitions.
- Tokenizer compatibility metadata.
- License notices.
- Model validation code.
- Example request files.

It does not contain multi-gigabyte model weights.

### **10.2 Manifest schema**

Each supported model must have a versioned JSON manifest.

Example:

`models/manifests/unlimited-ocr-v2.json`

```
{
  "schema": 1,
  "id": "unlimited-ocr-v2",
  "display_name": "Baidu Unlimited-OCR-2",
  "family": "unlimited-ocr",
  "model_version": "2",
  "upstream": {
    "repository": "baidu/Unlimited-OCR-2",
    "revision": "PINNED_HF_REVISION",
    "license": "MIT"
  },
  "architecture": {
    "type": "unlimited-ocr-v2",
    "vision_encoder": true,
    "sparse_reference_attention": true,
    "page_marker": "<PAGE>",
    "page_token_id": 128827
  },
  "quantization": {
    "format": "native-mixed",
    "supported": ["q4", "q8"],
    "default": "q4"
  },
  "files": {
    "weights": {
      "filename": "unlimited-ocr-v2-q4",
      "required": true,
      "sha256": "GENERATED_FROM_OFFICIAL_ARTIFACT"
    },
    "tokenizer": {
      "directory": "tokenizer",
      "required": true
    },
    "configuration": {
      "filename": "config.json",
      "required": true
    }
  },
  "capabilities": {
    "single_page": true,
    "base": true,
    "gundam": true,
    "multi_page_base": true,
    "multi_page_gundam": false,
    "streaming_base": true,
    "pdf": false
  },
  "qualification": {
    "status": "experimental",
    "upstream_parity": false,
    "native_memory_bound": "configuration-dependent"
  }
}
```

The revision and SHA256 values must be generated from actual selected artifacts. They must never be guessed or copied from another quantization.

### **10.3 V1 manifest**

The v1 manifest must specify:

- Exact upstream model repository.
- Immutable Hugging Face revision.
- Model configuration.
- Tokenizer files.
- Quantization.
- Weight hashes.
- Native engine compatibility.
- Image preprocessing profile.
- Supported generation parameters.

V1 and v2 must not share an implicit default manifest.

### **10.4 Model validation**

Before inference, validate:

1. Model file exists.
2. Tokenizer resources exist.
3. Required configuration files exist.
4. SHA256 matches when supplied.
5. Architecture is recognized.
6. Quantization is supported.
7. Tokenizer special tokens match expected values.
8. Image preprocessing profile is compatible.
9. Required backend is available.

The model loader must fail rather than silently loading an incompatible model.

### **10.5 Model download instructions**

The README should provide separate download instructions for each official model variant.

The CLI itself must never download model files.

This avoids hidden network dependencies, unpredictable model revisions and ambiguous licensing.

### **10.6 License and provenance**

The repository must include notices for:

- Unlimited-OCR model weights.
- Native inference engine.
- Metal implementation.
- Image codecs.
- Tokenizer library.
- JSON parser.
- PDF renderer, if included.
- Every statically linked third-party library.

The upstream repository's license must be verified for the exact model artifact and code being redistributed. Do not assume that a model repository license automatically grants redistribution rights for every converted or quantized checkpoint.

## **11. 4D component specification**

### **11.1 Component identity**

| Property            | Value                  |
| ------------------- | ---------------------- |
| Repository          | `miyako/Unlimited-OCR-2` |
| Component directory | `Unlimited-OCR-2.4dbase` |
| Namespace           | `UnlimitedOCR2`        |
| Public class        | `OCR`                  |
| Full host class     | `cs.UnlimitedOCR2.OCR` |
| Executable          | `unlimitedocr2`        |
| Minimum host        | 4D 20 R6+              |
| Execution           | `4D.SystemWorker`      |

This is a CLI-backed 4D component, not a native 4D plug-in.

The component must not privately load native libraries or require a separate 4D plug-in installation.

### **11.2 Constructor**

```
cs.UnlimitedOCR2.OCR.new(
    model : 4D.File;
    tokenizer : 4D.Folder;
    options : Object
) : cs.UnlimitedOCR2.OCR
```

Example:

```
var $model : 4D.File
var $tokenizer : 4D.Folder
var $ocr : cs.UnlimitedOCR2.OCR
var $options : Object

$model:=File("/models/unlimited-ocr-v2-q4"; fk posix path)
$tokenizer:=Folder("/models/tokenizer"; fk posix path)

$options:=New object
$options.backend:="metal"
$options.quantization:="q4"
$options.timeout:=1800
$options.profile:="base"

$ocr:=cs.UnlimitedOCR2.OCR.new($model; $tokenizer; $options)
```

Construction must not launch the executable or load the model.

It must validate arguments and remember constructor errors for reporting on the first operational method call.

### **11.3 Constructor options**

| Key               | Type    | Default        | Meaning                           |
| ----------------- | ------- | -------------- | --------------------------------- |
| `backend`         | Text    | `auto`         | `auto`, `cpu`, `metal`, `cuda`    |
| `quantization`    | Text    | Manifest value | `fp16`, `q8`, `q4`                |
| `profile`         | Text    | `base`         | `base` or `gundam`                |
| `timeout`         | Integer | 1800           | Operation timeout in seconds      |
| `threads`         | Integer | 0              | Automatic when 0                  |
| `memoryBudget`    | Integer | 0              | Memory admission budget in bytes  |
| `maxTokens`       | Integer | 20000          | Default generation limit          |
| `maxOutputTokens` | Integer | 0              | Total document output limit       |
| `windowPages`     | Integer | 1              | Streaming window size             |
| `temperature`     | Real    | 0              | Generation temperature            |
| `preserveRaw`     | Boolean | True           | Preserve original output          |
| `includeBlocks`   | Boolean | True           | Return typed block representation |
| `includeMarkdown` | Boolean | True           | Generate Markdown                 |

Unknown option keys must be ignored for forward compatibility.

Invalid known option values must return `invalid_argument`.

### **11.4 Public method contracts**

| Method           | Signature                                     | Purpose                       |
| ---------------- | --------------------------------------------- | ----------------------------- |
| `parse`          | `parse(image : 4D.File) : Object`             | Parse one image               |
| `parsePages`     | `parsePages(images : Collection) : Object`    | Parse ordered pages           |
| `parsePDF`       | `parsePDF(pdf : 4D.File) : Object`            | Parse a PDF                   |
| `parseDirectory` | `parseDirectory(folder : 4D.Folder) : Object` | Parse images in a directory   |
| `batch`          | `batch(files : Collection) : Object`          | Parse independent documents   |
| `version`        | `version() : Object`                          | CLI/model version             |
| `inspect`        | `inspect() : Object`                          | Model and backend information |
| `close`          | `close() : Object`                            | Release temporary resources   |

All methods are synchronous in version 1.

The class must not claim asynchronous operation unless a separate, explicitly designed job API is implemented.

### **11.5&#x20;**`parse()`

Input:

```
$result:=$ocr.parse($image)
```

The image must:

- Exist.
- Be readable.
- Have a supported image extension.
- Be decodable by the bundled image library.

Success:

```
{
  "ok": true,
  "value": {
    "text": "recognized text",
    "raw": "original model output",
    "markdown": "recognized text",
    "pages": [],
    "blocks": [],
    "statistics": {
      "elapsedMS": 4200
    }
  }
}
```

For v1, `markdown` may be a plain-text representation.

For v2, Markdown must be generated using the upstream-compatible layout parser.

### **11.6&#x20;**`parsePages()`

Input:

```
var $pages : Collection
$pages:=New collection($page1; $page2; $page3)

$result:=$ocr.parsePages($pages)
```

The collection order is authoritative.

Page ordering must not be determined by filenames, timestamps or filesystem enumeration.

A failure in an individual page must be identifiable by its original index and path.

For v2 streaming, page boundaries and document context must be retained according to the model's supported inference mode.

### **11.7&#x20;**`parsePDF()`

PDF processing must use a bundled native PDF renderer.

Recommended dependency: a pinned PDFium build, statically linked where the applicable distribution terms permit.

Required behavior:

- Render pages in document order.
- Support explicit DPI.
- Preserve page numbering.
- Respect page limits.
- Release rendered page buffers as soon as possible.
- Reject encrypted or unsupported documents with structured errors.
- Never modify the source PDF.

If PDFium cannot be packaged and qualified in the initial release, `parsePDF()` must return `unsupported_feature`. It must not quietly invoke Preview, Acrobat, Python or an external command-line PDF utility.

### **11.8&#x20;**`parseDirectory()`

The directory method must:

- Enumerate supported images.
- Sort naturally by filename.
- Preserve a deterministic order.
- Support configurable recursion.
- Return a separate result for every document.
- Continue after individual document failures when batch mode is enabled.

Supported extensions:

`.png`, `.jpg`, `.jpeg`, `.webp`.

TIFF and multipage TIFF may be added after explicit qualification.

### **11.9&#x20;**`batch()`

Batch operations must process independent documents.

The default concurrency is one. Parallel execution must be explicitly configured and constrained by the memory budget.

One failed document must not discard successful results from other documents.

### **11.10&#x20;**`version()`

Returns:

```
{
  "ok": true,
  "value": {
    "component": "0.1.0",
    "cli": "0.1.0",
    "protocol": 1,
    "engine": "native-c",
    "model": "unlimited-ocr-v2",
    "backend": "metal"
  }
}
```

### **11.11&#x20;**`inspect()`

Returns model compatibility information without running inference:

```
{
  "ok": true,
  "value": {
    "model": "unlimited-ocr-v2",
    "quantization": "q4",
    "backend": "metal",
    "capabilities": {
      "singlePage": true,
      "multiPage": true,
      "streaming": true,
      "pdf": false
    },
    "qualification": "experimental"
  }
}
```

Capabilities must be derived from the actual manifest and engine, not hardcoded independently.

### **11.12&#x20;**`close()`

The method must:

- Release temporary files.
- Close active sessions.
- Release engine resources owned by the class.
- Reject further operations after closure.
- Be safe to call repeatedly.

### **11.13 4D result and error conventions**

Every public method returns an Object.

Success:

```
{
  ok: True;
  value: New object(...)
}
```

Failure:

```
{
  ok: False;
  error: New object(
    "code"; "invalid_argument";
    "message"; "Model file does not exist";
    "details"; New object(...)
  )
}
```

The component must preserve `stdout`, `stderr` and `exitCode` when the process has launched.

Prelaunch errors must not invent process exit codes.

Recommended error codes:

| Code                       | Meaning                                       |
| -------------------------- | --------------------------------------------- |
| `invalid_argument`         | Invalid method argument                       |
| `missing_executable`       | Bundled CLI missing                           |
| `unsupported_platform`     | Host OS unsupported                           |
| `unsupported_architecture` | CPU architecture unsupported                  |
| `missing_model`            | Model weights unavailable                     |
| `invalid_model`            | Manifest or model incompatibility             |
| `missing_tokenizer`        | Tokenizer resources unavailable               |
| `launch_failed`            | Process could not start                       |
| `process_error`            | CLI returned nonzero                          |
| `timeout`                  | Operation timed out                           |
| `out_of_memory`            | Resource admission failure                    |
| `invalid_protocol`         | Malformed or unexpected JSONL                 |
| `image_error`              | Input image failure                           |
| `pdf_error`                | PDF processing failure                        |
| `incomplete_document`      | Generation stopped before document completion |
| `unsupported_feature`      | Requested functionality unavailable           |

### **11.14 Process adapter**

Retain the generic process architecture from Unlimited-SVG:

- `_CLI`: resolves bundled executable and platform.
- `_Process`: starts `SystemWorker`, captures output and handles timeout.
- `_Protocol`: validates JSONL and assembles result events.
- `_Model`: validates model and tokenizer files.
- `OCR`: public feature API.

All executable paths must be resolved from component `/RESOURCES/bin`.

No PATH lookup is permitted.

No shell is permitted.

All arguments must be individually quoted using the existing cross-platform argument quoting implementation.

The executable must receive UTF-8 paths correctly, including Unicode and whitespace.

The component must close stdin immediately after launch when using file-based requests.

Temporary request and output files must be created in a controlled temporary directory and removed after successful processing or failure.

### **11.15 Process concurrency**

A single 4D object must not start overlapping operations that mutate the same temporary request/result files.

The implementation must either:

- Serialize operations per object, or
- Assign unique request identifiers and unique temporary files to each invocation.

Independent `OCR` instances may execute concurrently subject to system memory limits.

## **12. Markdown conversion and layout parser**

The layout parser should be independent of the inference engine.

This is important because it allows the component to support different model versions without rewriting its document model.

### **12.1 Parser stages**

```
Raw model output
      |
      v
Page splitting
      |
      v
Block extraction
      |
      v
Metadata extraction
      |
      v
Coordinate normalization
      |
      v
Cross-page relationship resolution
      |
      v
Typed document representation
      |
      +------> JSON
      |
      +------> Markdown
      |
      +------> Raw text
```

### **12.2 Block categories**

The parser should recognize:

- `text`
- `title`
- `header`
- `footer`
- `page_number`
- `image`
- `figure`
- `chart`
- `seal`
- `table`
- `image_caption`
- `image_footnote`
- `page_footnote`
- `equation`
- `ref_text`
- `aside_text`
- `algorithm`

It must preserve `cross_` and `append_` variants.

Unknown block types must not cause the entire document to fail unless the underlying syntax is structurally invalid.

### **12.3 Coordinates**

V1 and v2 use different coordinate scales.

The parser must use the model-family-specific scale:

| Model | Coordinate scale |
| ----- | ---------------- |
| V1    | 999              |
| V2    | 1000             |

Conversion:

\\[ x\_{\mathrm{normalized}} = \frac{x\_{\mathrm{raw}}}{S} \\]

where \\(S\\) is the scale for the relevant model.

The parser must preserve zero-width and zero-height boxes. It must not reorder coordinates or clip them silently.

### **12.4 Cross-page tables**

Cross-page table merging must follow upstream behavior.

It must:

- Identify `cross_table` and `append_table` sequences.
- Preserve the original page references.
- Merge in reading order.
- Avoid duplicating repeated header rows according to upstream semantics.
- Preserve HTML table markup.
- Validate `colspan` and `rowspan` values.
- Retain raw fragments for inspection.

### **12.5 Markdown rules**

- Heading levels map to Markdown heading prefixes.
- Paragraphs retain reading order.
- Tables remain HTML tables.
- Equations retain LaTeX.
- Images become references to extracted image files when available.
- Page boundaries remain represented in metadata.
- Unknown block types remain visible rather than disappearing.

The parser must not claim that a syntactically valid output is complete if generation terminated at a token limit.

## **13. Performance, memory and recovery**

### **13.1 Memory admission**

Before beginning a document window, estimate memory for:

- Model weights.
- KV cache.
- Visual embeddings.
- Image tensors.
- Image tiling and patch buffers.
- Attention working state.
- Output token buffers.
- Continuation state.
- Temporary copies during cache transitions.

Reject a window before large allocations when the configured budget cannot accommodate it.

### **13.2 Streaming behavior**

The v2 streaming implementation should follow the native project's bounded-window design.

It must:

1. Process pages in order.
2. Retain only the necessary previous-page context.
3. Preserve the next-page lookahead cache.
4. Carry attention state according to the verified upstream continuation algorithm.
5. Avoid duplicating output text from retained context.
6. Detect incomplete windows.
7. Release temporary allocations after each window.
8. Keep the engine usable after cancellation or failure.

Streaming is an approximation of full-history inference. This limitation must be documented.

### **13.3 Cancellation**

The CLI must support graceful cancellation.

On cancellation:

- Stop accepting new page work.
- Complete or abort the active inference operation safely.
- Release temporary GPU buffers.
- Release session state.
- Emit a cancellation event if possible.
- Return the appropriate exit code.
- Leave the process in a clean state.

The 4D component must not assume that killing a process always releases GPU resources immediately.

### **13.4 Performance measurements**

Record:

- Model loading time.
- First inference latency.
- Warm inference latency.
- Page throughput.
- Document throughput.
- Native peak memory.
- Process RSS.
- GPU allocation measurements where available.
- Token generation speed.

Do not advertise a fixed memory ceiling based only on native allocation counters.

## **14. Acceptance tests**

Acceptance must cover the native engine, CLI, protocol, model compatibility, component packaging and real 4D execution.

A successful compilation is not acceptance.

### **14.1 Native engine tests**

| ID   | Test                        | Expected result                                  |
| ---- | --------------------------- | ------------------------------------------------ |
| N001 | Load valid v1 model         | Success                                          |
| N002 | Load valid v2 Q4 model      | Experimental success                             |
| N003 | Missing model file          | Structured error                                 |
| N004 | Missing tokenizer           | Structured error                                 |
| N005 | Invalid architecture        | Rejected                                         |
| N006 | Invalid quantization        | Rejected                                         |
| N007 | Corrupt model file          | Structured error                                 |
| N008 | Valid PNG image             | Successful decoding                              |
| N009 | Valid JPEG image            | Successful decoding                              |
| N010 | Valid WebP image            | Successful decoding                              |
| N011 | Corrupt image               | Image error                                      |
| N012 | Very large image            | Safe resource rejection or successful processing |
| N013 | Unicode image path          | Successful loading                               |
| N014 | Repeated inference          | Stable behavior                                  |
| N015 | Close engine twice          | Safe                                             |
| N016 | Inference after close       | Explicit error                                   |
| N017 | Memory budget exceeded      | Rejected before large allocation                 |
| N018 | Engine reused after failure | Successful subsequent inference                  |

### **14.2 Tokenizer compatibility tests**

This is one of the most important test groups.

For every qualified model:

- Compare native and upstream Python tokenization.
- Compare token IDs for ordinary English.
- Compare Japanese.
- Compare Chinese.
- Compare mixed Unicode and ASCII.
- Compare punctuation.
- Compare whitespace and line breaks.
- Compare special tokens.
- Compare empty strings.
- Compare long inputs.
- Compare decoding with special-token preservation enabled and disabled.

**Acceptance requirement:** 100% token-ID equality for the shared test vectors.

A tokenizer that produces plausible-looking text but different token IDs is not acceptable.

### **14.3 Model inference tests**

Use a fixed test corpus with known input images and frozen expected outputs.

Required test categories:

1. Simple printed text.
2. Multicolumn documents.
3. Tables.
4. Invoices.
5. Forms.
6. Japanese documents.
7. Chinese documents.
8. Mixed-language documents.
9. Small text.
10. Rotated scans.
11. Low-resolution scans.
12. Dense scientific documents.

For deterministic decoding, verify exact token IDs where possible.

For nondeterministic decoding, use semantic and OCR-quality measurements rather than exact string equality.

Do not compare output strings from different model revisions as though they were interchangeable.

### **14.4 Multi-page tests**

| ID    | Test                      | Expected result            |
| ----- | ------------------------- | -------------------------- |
| MP001 | Two-page document         | Both pages returned        |
| MP002 | Reversed page order       | Reversed output order      |
| MP003 | Blank first page          | Page number retained       |
| MP004 | Blank middle page         | Page numbering retained    |
| MP005 | Blank last page           | Page numbering retained    |
| MP006 | Ten-page document         | Complete ordered output    |
| MP007 | Duplicate page image      | Both occurrences retained  |
| MP008 | Missing page image        | Explicit failure           |
| MP009 | Invalid page sequence     | Rejected                   |
| MP010 | Page output limit reached | Incomplete status reported |

### **14.5 Streaming tests**

V2 streaming must pass:

- Three-page, one-page-window processing.
- At least two consecutive window transitions.
- Five-page, two-page-window processing.
- Blank first and last pages.
- Lookahead reuse.
- Text continuing across a window boundary.
- Correct page ordering.
- No duplicate output.
- Streamed output equals joined output.
- Early stream closure.
- Cancellation.
- Input iterator failure.
- Memory admission rejection.
- Engine recovery following each failure.

For memory acceptance, repeat the same document sequence at increasing lengths, consuming and discarding streamed output.

At fixed window settings, the steady-state native working set must plateau within an agreed measurement tolerance.

The process RSS must be measured separately.

### **14.6 CLI tests**

The `tests/cli-contract.json` file must contain deterministic command vectors.

Example:

```
{
  "schema": 1,
  "cases": [
    {
      "args": ["--version"],
      "exitCode": 0,
      "stdoutPattern": "(?s).*",
      "stderr": ""
    },
    {
      "args": ["--help"],
      "exitCode": 0,
      "stdoutPattern": "(?s).*parse.*parse-pages.*",
      "stderr": ""
    },
    {
      "args": ["parse"],
      "exitCode": 1,
      "stdout": "",
      "stderrPattern": "(?s).*"
    },
    {
      "args": ["--unknown"],
      "exitCode": 1,
      "stdout": "",
      "stderrPattern": "(?s).*"
    }
  ]
}
```

These are protocol skeleton vectors. Final expected diagnostics must be replaced with the exact documented messages and exact stream framing.

Additional CLI cases:

- Model path with spaces.
- Tokenizer path with Unicode.
- Request file with Unicode.
- Invalid JSON.
- Invalid protocol version.
- Missing request file.
- Invalid image path.
- Unsupported backend.
- Timeout.
- Out-of-memory.
- Partial document failure.
- Successful batch.
- Missing executable resources.
- No model download attempt.
- Working directory unrelated to executable location.

### **14.7 JSONL protocol tests**

The protocol suite must verify:

- Every event is independently valid JSON.
- Every event contains protocol and request identifiers.
- Sequence numbers increase monotonically.
- Page events retain input order.
- Error events contain error codes.
- No diagnostic output contaminates stdout.
- All text is valid UTF-8.
- Embedded newlines are correctly JSON-escaped.
- Unicode survives a complete round trip.
- Large documents do not truncate output.
- A missing completion event is treated as an incomplete request.
- Duplicate sequence numbers are rejected.
- Unexpected protocol versions are rejected.

### **14.8 Layout parser tests**

Use the upstream v2 parser as the behavioral reference.

Test:

- Multiple pages.
- Empty pages.
- Heading levels.
- Blocks without bounding boxes.
- Blocks with zero-size boxes.
- Unknown labels.
- Cross-page text.
- Cross-page tables.
- Append blocks.
- Merge markers.
- HTML table spans.
- LaTeX equations.
- Unicode content.
- Malformed block metadata.
- Truncated model output.

The parser must preserve original raw text even when normalized parsing fails.

### **14.9 4D host tests**

The real 4D fixture must compile and execute the namespaced class:

```
cs.UnlimitedOCR2.OCR.new(...)
```

Required cases:

| ID   | Test                               |
| ---- | ---------------------------------- |
| H001 | Constructor with valid files       |
| H002 | Constructor with missing model     |
| H003 | Constructor with missing tokenizer |
| H004 | Constructor with invalid options   |
| H005 | Version retrieval                  |
| H006 | Model inspection                   |
| H007 | Single image parsing               |
| H008 | Multi-page parsing                 |
| H009 | Unicode filename                   |
| H010 | Path containing spaces             |
| H011 | Missing image                      |
| H012 | Invalid image                      |
| H013 | Process timeout                    |
| H014 | Missing bundled executable         |
| H015 | Unsupported architecture           |
| H016 | Invalid JSONL response             |
| H017 | Partial result                     |
| H018 | Engine cleanup                     |
| H019 | Repeated close                     |
| H020 | Batch failure recovery             |

The host fixture must test both source and compiled component modes.

It must also test a renamed copy of the actual executable to ensure that executable resolution does not depend on its original filename or PATH.

### **14.10 Cross-platform acceptance**

Every release target must be built and tested on a native runner.

| Check                    | macOS arm64 | macOS x86_64 | Windows x64 |
| ------------------------ | ----------- | ------------ | ----------- |
| Native compilation       | Required    | Required     | Required    |
| CLI version              | Required    | Required     | Required    |
| CLI argument tests       | Required    | Required     | Required    |
| Static dependency audit  | Required    | Required     | Required    |
| Model loading            | Required    | Required     | Required    |
| Image processing         | Required    | Required     | Required    |
| Real inference           | Required    | Required     | Required    |
| 4D compilation           | Required    | Required     | Required    |
| Compiled host acceptance | Required    | Required     | Required    |
| Package validation       | Required    | Required     | Required    |

A platform without a qualified inference backend cannot be published as a supported inference target.

## **15. CI and release engineering**

### **15.1 CI workflows**

Follow the workflow organization of Unlimited-SVG.

| Workflow     | Purpose                                          |
| ------------ | ------------------------------------------------ |
| CI           | Tests and source validation                      |
| Bump version | Updates source version metadata                  |
| Build        | Native builds, acceptance, packaging and release |

### **15.2 CI stages**

The CI pipeline should execute:

1. Repository identity validation.
2. Source formatting.
3. Static analysis.
4. CMake configuration.
5. Native compilation.
6. Unit tests.
7. CLI contract tests.
8. Protocol tests.
9. Dependency audit.
10. Binary manifest generation.
11. Architecture validation.
12. Package assembly checks.

Model-dependent tests should use explicitly provisioned test weights. CI must not silently download arbitrary model revisions.

### **15.3 Build workflow**

The release workflow must:

1. Build on native architecture runners.
2. Compile the CLI.
3. Run native tests.
4. Run CLI contract tests.
5. Run actual model inference on provisioned hardware.
6. Assemble platform resources.
7. Validate static-linkage requirements.
8. Compile the 4D component with `tool4d`.
9. Run source host tests.
10. Pack the component.
11. Run compiled host tests.
12. Verify release assets and checksums.
13. Create the GitHub release only after acceptance.

### **15.4 Release artifacts**

Recommended assets:

| Artifact                           | Contents                    |
| ---------------------------------- | --------------------------- |
| `Unlimited-OCR-2.zip`                | Complete 4D component       |
| `unlimitedocr2-macos-universal.zip` | Universal macOS executable  |
| `unlimitedocr2-windows-x64.zip`     | Windows executable          |
| `build-manifest.json`              | Build provenance            |
| `SHA256SUMS`                       | Artifact checksums          |
| `LICENSES.zip`                     | Third-party license notices |

The standalone CLI distributions must be byte-identical to the executables included in the component.

### **15.5 Versioning**

Use prefix-free SemVer:

```
0.1.0
0.2.0
0.3.0
1.0.0
```

Do not use `v0.1.0` component tags.

Keep these versions distinct:

- Component version.
- CLI version.
- JSONL protocol version.
- Native engine version.
- Model version.

The component and CLI may share a version number initially, but protocol and model versions must not be inferred from it.

### **15.6 Signing**

Windows releases should use the same centralized signing workflow used by Unlimited-SVG, if configured.

Signing must occur after the executable has passed native tests.

The signing stage must verify:

- PE architecture.
- Executable hash.
- Authenticode signature.
- Certificate chain.
- Publisher.
- Exact artifact identity.

No credentials should be stored in the repository or exposed to build scripts.

## **16. Documentation requirements**

The repository must provide the following developer documentation.

| Document                       | Contents                                             |
| ------------------------------ | ---------------------------------------------------- |
| `README.md`                    | Installation, model downloads, quick start, examples |
| `AGENTS.md`                    | Implementation and repository maintenance rules      |
| `CLI.md`                       | Exact CLI arguments, exit codes and protocol         |
| `PROTOCOL.md`                  | JSONL schemas and event ordering                     |
| `ARCHITECTURE.md`              | Native engine, frontend and component boundaries     |
| `MODELS.md`                    | Model compatibility and manifests                    |
| `BUILD.md`                     | CMake, dependencies and platform builds              |
| `TESTING.md`                   | Acceptance tests and qualification requirements      |
| `LICENSES.md`                  | Third-party licensing and provenance                 |
| `Documentation/Classes/OCR.md` | Complete 4D public API                               |

The 4D class documentation must include every public method, parameter type, option, result structure, error code and example.

The README must include a complete working example:

```
var $model : 4D.File
var $tokenizer : 4D.Folder
var $image : 4D.File

var $ocr : cs.UnlimitedOCR2.OCR
var $result : Object

$model:=File("/models/unlimited-ocr-v2-q4"; fk posix path)
$tokenizer:=Folder("/models/tokenizer"; fk posix path)
$image:=File("/documents/invoice.png"; fk posix path)

$ocr:=cs.UnlimitedOCR2.OCR.new($model; $tokenizer)

$result:=$ocr.parse($image)

If ($result.ok)

    // Recognized text
    $text:=$result.value.text

    // Structured document
    $blocks:=$result.value.blocks

    // Markdown
    $markdown:=$result.value.markdown

Else

    ALERT($result.error.code+": "+$result.error.message)

End if

$ocr.close()
```

## **17. Implementation order for the developer**

The implementation should be carried out in this order. Avoid developing the 4D wrapper before the native engine contract is established.

1. **Phase 1 — Repository and upstream inspection**
   - Pin `masc-it/unlimitedocr.c`.
   - Inspect its complete public C API.
   - Inspect model conversion and tokenizer dependencies.
   - Establish model artifact revisions.
   - Verify redistribution licenses.

   Must complete first
2. **Phase 2 — Native frontend**
   - Implement image loading.
   - Implement preprocessing.
   - Implement tokenizer integration.
   - Implement prompt construction.
   - Implement native decoding.
   - Verify token-ID parity against Python.
3. **Phase 3 — Native CLI**
   - Implement argument parser.
   - Implement JSONL protocol.
   - Implement model manifest validation.
   - Implement single-image parsing.
   - Implement multi-page parsing.
   - Implement structured errors.
4. **Phase 4 — Native document parser**
   - Implement v1/v2 output parsing.
   - Implement typed document objects.
   - Implement bounding boxes.
   - Implement Markdown generation.
   - Implement cross-page table handling.
5. **Phase 5 — 4D component**
   - Implement `OCR.4dm`.
   - Implement `_CLI`, `_Process` and `_Protocol`.
   - Implement constructor and public methods.
   - Implement temporary-file management.
   - Implement source and compiled host tests.
6. **Phase 6 — Multi-page streaming**
   - Implement v2 streaming.
   - Implement bounded memory admission.
   - Implement cancellation.
   - Implement recovery.
   - Run long-document acceptance tests.
7. **Phase 7 — Platform builds**
   - macOS arm64.
   - macOS x86_64.
   - Windows x64.
   - Static dependency verification.
   - Native model qualification.
8. **Phase 8 — Release**
   - Complete documentation.
   - Complete license audit.
   - Build component ZIP.
   - Compile and test with `tool4d`.
   - Verify release artifacts.
   - Publish.

## **18. Mandatory engineering decisions and prohibitions**

These are non-negotiable requirements.

1. Do not introduce Python as a runtime dependency.
2. Do not require vLLM, SGLang or a separately running inference server.
3. Do not claim CUDA support until a real CUDA backend is implemented and qualified.
4. Do not claim Windows inference support based on successful compilation alone.
5. Do not silently fall back from v2 to v1.
6. Do not discard raw model output.
7. Do not silently merge document blocks using invented rules.
8. Do not treat token-limit termination as successful document completion.
9. Do not use an unpinned tokenizer or model revision.
10. Do not load model files from network locations at inference time.
11. Do not expose C++ objects or STL types across the C ABI.
12. Do not use shell invocation for process execution.
13. Do not declare a memory limit based solely on native allocation accounting.
14. Do not publish an artifact without successful compiled 4D host acceptance.

## **19. Reference implementation sources**

The developer should read these sources before implementation.

| Source                                                                                                                                     | What to extract                                                                       |
| ------------------------------------------------------------------------------------------------------------------------------------------ | ------------------------------------------------------------------------------------- |
| [miyako/Unlimited-SVG](https://github.com/miyako/Unlimited-SVG?utm_source=chatgpt.com)                                                     | Component structure, packaging, SystemWorker integration, build and release workflows |
| [Unlimited-SVG AGENTS.md](https://github.com/miyako/Unlimited-SVG/blob/main/AGENTS.md?utm_source=chatgpt.com)                              | Repository implementation and acceptance rules                                        |
| [masc-it/unlimitedocr.c](https://github.com/masc-it/unlimitedocr.c?utm_source=chatgpt.com)                                                 | Native engine and C ABI                                                               |
| [Native 0.7.0 release notes](https://github.com/masc-it/unlimitedocr.c/blob/main/docs/release_0.7.0.md?utm_source=chatgpt.com)             | V2 streaming and limitations                                                          |
| [V2 multi-page implementation plan](https://github.com/masc-it/unlimitedocr.c/blob/main/docs/plan_v2_multi_page.md?utm_source=chatgpt.com) | Continuation, memory and recovery behavior                                            |
| [Baidu Unlimited-OCR](https://github.com/baidu/Unlimited-OCR?utm_source=chatgpt.com)                                                       | Upstream inference and model formats                                                  |
| [Baidu output postprocessor](https://github.com/baidu/Unlimited-OCR/blob/main/utils/process_unlimitedOCR2.py?utm_source=chatgpt.com)       | Layout and Markdown conversion                                                        |
| [4D SystemWorker](https://developer.4d.com/docs/API/SystemWorkerClass?utm_source=chatgpt.com)                                              | Process invocation                                                                    |
| [4D Components](https://developer.4d.com/docs/Project/components?utm_source=chatgpt.com)                                                   | Component deployment                                                                  |
| [4D Plugin SDK](https://github.com/4d/4D-Plugin-SDK?utm_source=chatgpt.com)                                                                | Not required for this CLI-backed architecture                                         |

## **20. Final technical assessment**

There are three decisions I would preserve throughout implementation.

**First: use the native C implementation rather than rebuilding the inference engine.**

The native project has already done substantial work on Metal inference, memory handling, quantization and v2 document continuation. Reimplementing that would duplicate considerable effort.

**Second: make the standalone C++ frontend the main engineering challenge.**

The existing Python frontend is the missing piece between the native inference engine and a truly self-contained 4D component. Tokenization, image preprocessing and output decoding need particularly rigorous compatibility tests.

**Third: make document processing a first-class API.**

Do not build an API that merely returns a string. Preserve the page structure, block geometry, raw model output, table relationships and Markdown representation.

That will make the component considerably more useful to 4D developers than a conventional OCR wrapper.

**Recommended first release**

# **Unlimited-OCR-2 0.1.0**

- Native C/Metal inference core.
- C++17 standalone executable.
- No Python runtime.
- Unlimited-OCR v1 production support.
- Unlimited-OCR-2 Q4 experimental support.
- Single and ordered multi-page image processing.
- Raw output, typed blocks and Markdown.
- JSONL protocol.
- 4D component with `cs.UnlimitedOCR2.OCR`.
- macOS Apple Silicon as the initial qualified platform.
- Cross-platform packaging as a subsequent qualification milestone.

**One final distinction:** I would not make v2 streaming or Windows inference a prerequisite for publishing the first usable component. Establish a reliable native v1 implementation and a clean 4D API first. Then add the more ambitious document-processing capabilities without destabilizing the foundation.

This is the implementation specification I would hand to a developer or coding agent as the project brief.