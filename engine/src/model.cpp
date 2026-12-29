// Model manifest loading and validation (DESIGN.md section 10).
#include "unlimitedocr/model.hpp"

#include <fstream>
#include <sstream>

#include "nlohmann/json.hpp"

namespace unlimitedocr::model {

const char* family_name(ModelFamily family) noexcept {
    switch (family) {
    case ModelFamily::UnlimitedOCRV1: return "unlimited-ocr-v1";
    case ModelFamily::UnlimitedOCRV2: return "unlimited-ocr-v2";
    }
    return "unknown";
}

const char* quantization_name(Quantization quantization) noexcept {
    switch (quantization) {
    case Quantization::FP16: return "fp16";
    case Quantization::Q8: return "q8";
    case Quantization::Q4: return "q4";
    case Quantization::Unknown: return "unknown";
    }
    return "unknown";
}

const char* profile_name(Profile profile) noexcept {
    switch (profile) {
    case Profile::Base: return "base";
    case Profile::Gundam: return "gundam";
    }
    return "base";
}

namespace {

Result<std::string> read_text_file(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return make_error<std::string>(ErrorCode::IoError,
                                       "cannot read file: " + path.string());
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return Result<std::string>::success(ss.str());
}

std::string json_string(const nlohmann::json& j, const char* key,
                        const std::string& fallback = {}) {
    if (!j.is_object()) return fallback;
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return fallback;
    return it->get<std::string>();
}

} // namespace

Result<ModelManifest> load_manifest(const std::filesystem::path& path) {
    auto text = read_text_file(path);
    if (!text.ok()) {
        return make_error<ModelManifest>(text.error.code, text.error.message);
    }
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(text.value.value());
    } catch (const std::exception& e) {
        return make_error<ModelManifest>(ErrorCode::InvalidRequest,
                                         "invalid manifest JSON: " + path.string(),
                                         e.what());
    }
    if (!j.is_object()) {
        return make_error<ModelManifest>(ErrorCode::InvalidRequest,
                                         "manifest must be a JSON object");
    }
    ModelManifest m;
    m.id = json_string(j, "id");
    if (m.id.empty()) {
        return make_error<ModelManifest>(ErrorCode::InvalidRequest,
                                         "manifest missing 'id'");
    }
    m.version = json_string(j, "model_version");
    if (m.version.empty()) m.version = json_string(j, "version");

    // Family: explicit "family"+"model_version" or id suffix.
    const std::string family = json_string(j, "family");
    const std::string arch_type = json_string(j, "architecture.type");
    const std::string idl = [&] { std::string s = m.id; for (char& c : s) c = std::tolower(static_cast<unsigned char>(c)); return s; }();
    if (m.version == "2" || idl.find("v2") != std::string::npos ||
        arch_type.find("v2") != std::string::npos) {
        m.family = ModelFamily::UnlimitedOCRV2;
    } else if (m.version == "1" || idl.find("v1") != std::string::npos ||
               arch_type.find("v1") != std::string::npos || family == "unlimited-ocr") {
        m.family = ModelFamily::UnlimitedOCRV1;
    } else {
        return make_error<ModelManifest>(ErrorCode::UnsupportedModel,
                                         "unrecognized model family in manifest '" + m.id + "'");
    }

    // Quantization.
    const auto quant = j.find("quantization");
    std::string qformat;
    if (quant != j.end() && quant->is_object()) {
        qformat = json_string(*quant, "format");
        const auto def = quant->find("default");
        if (qformat.empty() && def != quant->end() && def->is_string()) {
            qformat = def->get<std::string>();
        }
    }
    if (qformat == "fp16" || qformat == "fp16-baseline") m.quantization = Quantization::FP16;
    else if (qformat == "q8" || qformat == "mixed-q8_0" || qformat == "mixed_q8_0") m.quantization = Quantization::Q8;
    else if (qformat == "q4" || qformat == "mixed-q4" || qformat == "mixed_q4" ||
             qformat == "native-mixed") m.quantization = Quantization::Unknown; // resolved by file probe
    else m.quantization = Quantization::Unknown;

    // Files: weights path may be explicit or a filename resolved later.
    if (j.contains("files") && j["files"].is_object()) {
        const auto& files = j["files"];
        if (files.contains("weights") && files["weights"].is_object()) {
            const auto& w = files["weights"];
            if (w.contains("path") && w["path"].is_string()) {
                m.weights = w["path"].get<std::string>();
            } else if (w.contains("filename") && w["filename"].is_string()) {
                m.weights = w["filename"].get<std::string>();
            }
        }
        if (files.contains("tokenizer") && files["tokenizer"].is_object()) {
            const auto& t = files["tokenizer"];
            if (t.contains("path") && t["path"].is_string()) {
                m.tokenizer = t["path"].get<std::string>();
            } else if (t.contains("directory") && t["directory"].is_string()) {
                m.tokenizer = t["directory"].get<std::string>();
            }
        }
        if (files.contains("configuration") && files["configuration"].is_object()) {
            const auto& c = files["configuration"];
            if (c.contains("path") && c["path"].is_string()) {
                m.configuration = c["path"].get<std::string>();
            } else if (c.contains("filename") && c["filename"].is_string()) {
                m.configuration = c["filename"].get<std::string>();
            }
        }
    }
    // Flat fallbacks.
    if (m.weights.empty()) {
        m.weights = json_string(j, "weights_path");
        if (m.weights.empty()) m.weights = json_string(j, "weights");
    }
    if (m.tokenizer.empty()) {
        m.tokenizer = json_string(j, "tokenizer_path");
        if (m.tokenizer.empty()) m.tokenizer = json_string(j, "tokenizer");
    }
    if (m.configuration.empty()) {
        m.configuration = json_string(j, "config_path");
        if (m.configuration.empty()) m.configuration = json_string(j, "configuration");
    }

    const auto upstream = j.find("upstream");
    if (upstream != j.end() && upstream->is_object()) {
        m.upstream_repository = json_string(*upstream, "repository");
        m.upstream_revision = json_string(*upstream, "revision");
    }
    m.sha256 = json_string(j, "sha256");
    if (m.sha256.empty() && j.contains("files") && j["files"].is_object() &&
        j["files"].contains("weights") && j["files"]["weights"].is_object()) {
        m.sha256 = json_string(j["files"]["weights"], "sha256");
    }

    const auto caps = j.find("capabilities");
    if (caps != j.end() && caps->is_object()) {
        auto flag = [&](const char* k) {
            auto it = caps->find(k);
            return it != caps->end() && it->is_boolean() && it->get<bool>();
        };
        m.supports_single_page = flag("single_page");
        m.supports_multi_page = flag("multi_page_base") || flag("multi_page");
        m.supports_streaming = flag("streaming_base") || flag("streaming");
    }
    if (!m.supports_single_page && !m.supports_multi_page) {
        // Default permissive when capabilities absent.
        m.supports_single_page = true;
        m.supports_multi_page = true;
        m.supports_streaming = m.family == ModelFamily::UnlimitedOCRV2;
    }
    // Relative file entries resolve against the manifest's own directory so a
    // manifest stays valid wherever the model tree is placed.
    const auto base = path.parent_path();
    auto resolve = [&](std::filesystem::path& p) {
        if (!p.empty() && p.is_relative()) p = (base / p).lexically_normal();
    };
    resolve(m.weights);
    resolve(m.tokenizer);
    resolve(m.configuration);
    return Result<ModelManifest>::success(std::move(m));
}

Result<ModelManifest> validate_model_files(const ModelManifest& manifest) {
    if (manifest.weights.empty()) {
        return make_error<ModelManifest>(ErrorCode::ModelLoadFailed,
                                         "manifest '" + manifest.id + "' has no weights path");
    }
    std::error_code ec;
    if (!std::filesystem::exists(manifest.weights, ec)) {
        return make_error<ModelManifest>(ErrorCode::ModelLoadFailed,
                                         "model weights not found: " + manifest.weights.string());
    }
    if (!std::filesystem::is_regular_file(manifest.weights, ec)) {
        return make_error<ModelManifest>(ErrorCode::ModelLoadFailed,
                                         "model weights is not a file: " + manifest.weights.string());
    }
    if (!manifest.tokenizer.empty()) {
        if (!std::filesystem::exists(manifest.tokenizer, ec)) {
            return make_error<ModelManifest>(ErrorCode::ModelLoadFailed,
                                             "tokenizer path not found: " + manifest.tokenizer.string());
        }
        // tokenizer may be a directory or a tokenizer.json file
        const bool is_dir = std::filesystem::is_directory(manifest.tokenizer, ec);
        const bool json = manifest.tokenizer.filename() == "tokenizer.json" ||
                          manifest.tokenizer.extension() == ".json";
        if (is_dir) {
            if (!std::filesystem::exists(manifest.tokenizer / "tokenizer.json", ec)) {
                return make_error<ModelManifest>(ErrorCode::TokenizerFailed,
                                                 "tokenizer directory lacks tokenizer.json: " +
                                                     manifest.tokenizer.string());
            }
        } else if (!json) {
            return make_error<ModelManifest>(ErrorCode::TokenizerFailed,
                                             "tokenizer path must be a directory or tokenizer.json: " +
                                                 manifest.tokenizer.string());
        }
    }
    if (!manifest.configuration.empty() &&
        !std::filesystem::exists(manifest.configuration, ec)) {
        return make_error<ModelManifest>(ErrorCode::ModelLoadFailed,
                                         "configuration not found: " + manifest.configuration.string());
    }
    return Result<ModelManifest>::success(manifest);
}

} // namespace unlimitedocr::model
