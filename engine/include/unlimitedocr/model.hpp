#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include "result.hpp"

namespace unlimitedocr::model {

enum class ModelFamily { UnlimitedOCRV1, UnlimitedOCRV2 };
enum class Quantization { FP16, Q8, Q4, Unknown };
enum class Profile { Base, Gundam };

struct ModelManifest {
    std::string id;
    std::string version;
    ModelFamily family = ModelFamily::UnlimitedOCRV1;
    Quantization quantization = Quantization::Unknown;

    std::filesystem::path weights;
    std::filesystem::path tokenizer;
    std::filesystem::path configuration;

    std::string upstream_repository;
    std::string upstream_revision;
    std::string sha256;

    bool supports_single_page = false;
    bool supports_multi_page = false;
    bool supports_streaming = false;
};

const char* family_name(ModelFamily family) noexcept;
const char* quantization_name(Quantization quantization) noexcept;
const char* profile_name(Profile profile) noexcept;

Result<ModelManifest> load_manifest(const std::filesystem::path& path);
Result<ModelManifest> validate_model_files(const ModelManifest& manifest);

} // namespace unlimitedocr::model
