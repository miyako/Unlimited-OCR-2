// unlimitedocr2 CLI: argument parsing, manifest handling and the JSONL
// document protocol. Feature logic lives in src/runner.cpp.
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#endif

#include "nlohmann/json.hpp"

#include "protocol.hpp"
#include "request.hpp"
#include "runner.hpp"
#include "unlimitedocr/model.hpp"

namespace fs = std::filesystem;

namespace {

using uocrcli::ExitCode;

const char* component_version = "21.0.2";

constexpr const char* kUsage = R"(unlimitedocr2 — Unlimited-OCR document parsing CLI

Usage:
  unlimitedocr2 --version
  unlimitedocr2 --help
  unlimitedocr2 inspect --model-manifest PATH
  unlimitedocr2 parse (--request PATH | --image PATH) --model PATH --tokenizer PATH [options]
  unlimitedocr2 parse-pages --request PATH --model PATH --tokenizer PATH [options]
  unlimitedocr2 batch --input PATH --output PATH --model PATH --tokenizer PATH [options]

Options:
  --model PATH             .uocr model weights (required for processing)
  --tokenizer PATH         tokenizer directory or tokenizer.json (required)
  --model-manifest PATH    model compatibility manifest (optional)
  --quantization Q         fp16 | q8 | q4 (must agree with the manifest)
  --profile P              base | gundam (default: base)
  --backend B              auto | metal | cpu (default: auto)
  --threads N              engine thread hint (0 = engine default)
  --ngl N                  GPU layer hint (accepted, currently unused)
  --timeout SECONDS        operation timeout (default: 1800)
  --max-tokens N           single-image generation limit
  --window-pages N         pages per streaming window (default: 1)
  --max-page-tokens N      per-page generation limit (default: 20000)
  --max-output-tokens N    document output limit (0 = unlimited)
  --memory-budget BYTES    native working-memory budget (0 = automatic)
  --max-pages N            maximum pages per document (0 = all)
  --output PATH            result destination (default: stdout)
  --result-format FMT      jsonl | json (default: jsonl)
  --log-level LEVEL        error | warn | info | debug (default: warn)
  --recursive              batch: descend into input subdirectories
  --jobs N                 batch: concurrent documents (currently sequential)
  --request PATH           JSONL protocol request file
  --image PATH             single input image (parse only)
  --input PATH             batch input: request JSON or image directory
)";

struct CliError : std::exception {
    explicit CliError(std::string m) : message(std::move(m)) {}
    const char* what() const noexcept override { return message.c_str(); }
    std::string message;
};

std::string uuid4() {
    std::random_device rd;
    std::uint64_t a = (static_cast<std::uint64_t>(rd()) << 32) | rd();
    std::uint64_t b = (static_cast<std::uint64_t>(rd()) << 32) | rd();
    a = (a & 0xffffffffffff0fffull) | 0x0000000000004000ull;
    b = (b & 0x3fffffffffffffffull) | 0x8000000000000000ull;
    char buf[37];
    std::snprintf(buf, sizeof(buf),
                  "%08x-%04x-%04x-%04x-%04x%08x",
                  static_cast<unsigned>(a >> 32),
                  static_cast<unsigned>((a >> 16) & 0xffff),
                  static_cast<unsigned>(a & 0xffff),
                  static_cast<unsigned>(b >> 48),
                  static_cast<unsigned>((b >> 16) & 0xffff),
                  static_cast<unsigned>(b & 0xffff));
    return buf;
}

void print_error(int exit_code, const std::string& code,
                 const std::string& message, const nlohmann::json& details = {}) {
    nlohmann::json e;
    e["protocol"] = 1;
    e["error"] = {{"code", code}, {"message", message}};
    if (!details.is_null() && !details.empty()) e["error"]["details"] = details;
    e["error"]["retryable"] = false;
    std::cerr << e.dump() << '\n';
    (void)exit_code;
}

enum class Command { None, Inspect, Parse, ParsePages, Batch };

struct Options {
    Command command = Command::None;
    bool version = false;
    bool help = false;

    std::string model;
    std::string tokenizer;
    std::string model_manifest;
    std::string quantization;
    std::string profile;
    bool profile_set = false;
    std::string backend;
    std::uint64_t threads = 0;
    std::uint64_t ngl = 0;
    double timeout = 1800.0;
    std::uint64_t max_tokens = 0;
    std::uint64_t window_pages = 0;
    std::uint64_t max_page_tokens = 0;
    std::uint64_t max_output_tokens = 0;
    std::uint64_t memory_budget = 0;
    std::uint64_t max_pages = 0;
    std::string output;
    std::string result_format;
    std::string log_level;
    bool recursive = false;
    std::uint64_t jobs = 1;
    std::string request;
    std::string image;
    std::string input;
};

bool is_uint_str(const std::string& s) {
    return !s.empty() && std::all_of(s.begin(), s.end(),
        [](char c) { return std::isdigit(static_cast<unsigned char>(c)); });
}

std::uint64_t to_u64(const std::string& s, const char* flag) {
    if (!is_uint_str(s)) throw CliError(std::string("invalid integer for ") + flag + ": " + s);
    std::uint64_t v = 0;
    for (char c : s) {
        const unsigned d = static_cast<unsigned>(c - '0');
        if (v > (UINT64_MAX - d) / 10) throw CliError(std::string("integer overflow for ") + flag);
        v = v * 10 + d;
    }
    return v;
}

Options parse_args(int argc, char* argv[]) {
    Options o;
    std::vector<std::string> positional;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        auto need = [&](const char* flag) -> std::string {
            if (++i >= argc) throw CliError(std::string("missing value for ") + flag);
            return argv[i];
        };
        auto seen = [&](std::string& slot, const char* flag) {
            if (!slot.empty()) throw CliError(std::string("duplicate argument ") + flag);
            slot = need(flag);
        };
        if (a == "--version") { o.version = true; continue; }
        if (a == "--help" || a == "-h") { o.help = true; continue; }
        if (a == "--recursive") { o.recursive = true; continue; }
        if (a == "inspect") { o.command = Command::Inspect; continue; }
        if (a == "parse") { o.command = Command::Parse; continue; }
        if (a == "parse-pages") { o.command = Command::ParsePages; continue; }
        if (a == "batch") { o.command = Command::Batch; continue; }
        if (a.rfind("--", 0) != 0) { positional.push_back(a); continue; }
        const std::string flag = a;
        if (flag == "--model") seen(o.model, "--model");
        else if (flag == "--tokenizer") seen(o.tokenizer, "--tokenizer");
        else if (flag == "--model-manifest") seen(o.model_manifest, "--model-manifest");
        else if (flag == "--quantization") seen(o.quantization, "--quantization");
        else if (flag == "--profile") { seen(o.profile, "--profile"); o.profile_set = true; }
        else if (flag == "--backend") seen(o.backend, "--backend");
        else if (flag == "--threads") o.threads = to_u64(need("--threads"), "--threads");
        else if (flag == "--ngl") o.ngl = to_u64(need("--ngl"), "--ngl");
        else if (flag == "--timeout") {
            const std::string v = need("--timeout");
            try {
                std::size_t pos = 0;
                o.timeout = std::stod(v, &pos);
                if (pos != v.size()) throw std::invalid_argument("trailing");
            } catch (...) { throw CliError("invalid --timeout: " + v); }
            if (!(o.timeout > 0)) throw CliError("--timeout must be positive");
        }
        else if (flag == "--max-tokens") o.max_tokens = to_u64(need("--max-tokens"), "--max-tokens");
        else if (flag == "--window-pages") o.window_pages = to_u64(need("--window-pages"), "--window-pages");
        else if (flag == "--max-page-tokens") o.max_page_tokens = to_u64(need("--max-page-tokens"), "--max-page-tokens");
        else if (flag == "--max-output-tokens") o.max_output_tokens = to_u64(need("--max-output-tokens"), "--max-output-tokens");
        else if (flag == "--memory-budget") o.memory_budget = to_u64(need("--memory-budget"), "--memory-budget");
        else if (flag == "--max-pages") o.max_pages = to_u64(need("--max-pages"), "--max-pages");
        else if (flag == "--output") seen(o.output, "--output");
        else if (flag == "--result-format") seen(o.result_format, "--result-format");
        else if (flag == "--log-level") seen(o.log_level, "--log-level");
        else if (flag == "--jobs") o.jobs = to_u64(need("--jobs"), "--jobs");
        else if (flag == "--request") seen(o.request, "--request");
        else if (flag == "--image") seen(o.image, "--image");
        else if (flag == "--input") seen(o.input, "--input");
        else throw CliError("unknown argument: " + flag);
    }
    if (!positional.empty()) throw CliError("unexpected argument: " + positional.front());
    if (o.command == Command::None && !o.version && !o.help) {
        throw CliError("missing command (inspect|parse|parse-pages|batch)");
    }
    if (o.version || o.help) return o;

    if (o.profile.empty()) o.profile = "base";
    if (o.backend.empty()) o.backend = "auto";
    if (o.result_format.empty()) o.result_format = "jsonl";
    if (o.log_level.empty()) o.log_level = "warn";
    if (o.profile != "base" && o.profile != "gundam")
        throw CliError("invalid --profile: " + o.profile);
    if (o.backend != "auto" && o.backend != "metal" && o.backend != "cpu")
        throw CliError("invalid --backend: " + o.backend);
    if (o.result_format != "jsonl" && o.result_format != "json")
        throw CliError("invalid --result-format: " + o.result_format);
    if (o.log_level != "error" && o.log_level != "warn" &&
        o.log_level != "info" && o.log_level != "debug")
        throw CliError("invalid --log-level: " + o.log_level);
    if (!o.quantization.empty() && o.quantization != "fp16" &&
        o.quantization != "q8" && o.quantization != "q4")
        throw CliError("invalid --quantization: " + o.quantization);
    if (o.jobs == 0) throw CliError("--jobs must be >= 1");

    switch (o.command) {
    case Command::Inspect:
        if (o.model_manifest.empty()) throw CliError("inspect requires --model-manifest");
        break;
    case Command::Parse:
        if (o.request.empty() && o.image.empty())
            throw CliError("parse requires --request or --image");
        if (!o.request.empty() && !o.image.empty())
            throw CliError("parse accepts either --request or --image, not both");
        [[fallthrough]];
    case Command::ParsePages:
        if (o.command == Command::ParsePages && o.request.empty())
            throw CliError("parse-pages requires --request");
        if (o.model.empty()) throw CliError("missing required --model");
        if (o.tokenizer.empty()) throw CliError("missing required --tokenizer");
        break;
    case Command::Batch:
        if (o.input.empty()) throw CliError("batch requires --input");
        if (o.output.empty()) throw CliError("batch requires --output");
        if (o.model.empty()) throw CliError("missing required --model");
        if (o.tokenizer.empty()) throw CliError("missing required --tokenizer");
        break;
    case Command::None: break;
    }
    return o;
}

// Loads and cross-checks the optional model manifest against --quantization.
unlimitedocr::model::ModelManifest load_manifest_opt(const Options& o, int& exit_code) {
    unlimitedocr::model::ModelManifest manifest;
    if (o.model_manifest.empty()) return manifest;
    auto m = unlimitedocr::model::load_manifest(o.model_manifest);
    if (!m.ok()) {
        print_error(exit_code = uocrcli::MODEL_ERROR, "MODEL_ERROR", m.error.message,
                    {{"path", o.model_manifest}});
        return manifest;
    }
    manifest = m.value.value();
    auto v = unlimitedocr::model::validate_model_files(manifest);
    if (!v.ok()) {
        print_error(exit_code = uocrcli::MODEL_ERROR, "MODEL_ERROR", v.error.message,
                    {{"path", o.model_manifest}});
        return manifest;
    }
    if (!o.quantization.empty()) {
        const std::string want = o.quantization;
        const std::string got = unlimitedocr::model::quantization_name(manifest.quantization);
        const bool match = (want == "fp16" && manifest.quantization == unlimitedocr::model::Quantization::FP16) ||
                           (want == "q8" && manifest.quantization == unlimitedocr::model::Quantization::Q8) ||
                           (want == "q4" && manifest.quantization == unlimitedocr::model::Quantization::Q4);
        if (!match) {
            print_error(exit_code = uocrcli::MODEL_ERROR, "MODEL_ERROR",
                        "--quantization " + want + " does not match manifest quantization " + got,
                        {{"path", o.model_manifest}});
        }
    }
    return manifest;
}

// Reads a request JSON file (single object, possibly multi-line).
uocrcli::RequestResult read_request_file(const std::string& path, const Options& o) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        uocrcli::RequestResult r;
        r.error = "cannot read request file: " + path;
        return r;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string text = ss.str();
    // Reject UTF-8 BOM and blank lines per protocol.
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xef &&
        static_cast<unsigned char>(text[1]) == 0xbb &&
        static_cast<unsigned char>(text[2]) == 0xbf) {
        uocrcli::RequestResult r;
        r.error = "UTF-8 BOM is not allowed in request files";
        return r;
    }
    std::istringstream lines(text);
    std::string line;
    std::string compact;
    while (std::getline(lines, line)) {
        if (!line.empty() && line.find_first_not_of(" \t\r") == std::string::npos) {
            uocrcli::RequestResult r;
            r.error = "blank lines are not allowed in request files";
            return r;
        }
        compact += line;
    }
    nlohmann::json j;
    try {
        j = nlohmann::json::parse(compact);
    } catch (const std::exception& e) {
        uocrcli::RequestResult r;
        r.error = std::string("invalid JSON request: ") + e.what();
        return r;
    }
    auto r = uocrcli::parse_request(j);
    if (!r.ok) return r;
    // CLI model arguments take precedence over the request's model section.
    if (!o.model.empty()) r.request.model_path = o.model;
    if (!o.tokenizer.empty()) r.request.tokenizer_path = o.tokenizer;
    return r;
}

uocrcli::RequestResult synthesize_image_request(const Options& o) {
    nlohmann::json j;
    j["protocol"] = 1;
    j["request_id"] = uuid4();
    j["operation"] = "parse";
    j["model"] = {{"id", "cli"}, {"path", o.model}, {"tokenizer", o.tokenizer}};
    nlohmann::json opts = nlohmann::json::object();
    opts["profile"] = o.profile;
    if (o.max_tokens) opts["max_page_tokens"] = o.max_tokens;
    if (o.max_output_tokens) opts["max_output_tokens"] = o.max_output_tokens;
    j["options"] = opts;
    j["documents"] = nlohmann::json::array({nlohmann::json{
        {"document_id", "image"},
        {"pages", nlohmann::json::array({nlohmann::json{
            {"page_number", 1}, {"image", o.image}}})}}});
    return uocrcli::parse_request(j);
}

uocrcli::RequestResult synthesize_batch_request(const Options& o) {
    // --input may be a request JSON file or a directory of images.
    std::error_code ec;
    if (fs::is_regular_file(o.input, ec)) {
        auto r = read_request_file(o.input, o);
        if (r.ok) return r;
        // Fall through to directory handling only if it looked like a dir.
        uocrcli::RequestResult bad;
        bad.error = r.error;
        return bad;
    }
    if (!fs::is_directory(o.input, ec)) {
        uocrcli::RequestResult r;
        r.error = "batch --input is neither a readable request file nor a directory: " + o.input;
        return r;
    }
    std::vector<fs::path> images;
    auto collect = [&](auto&& self, const fs::path& dir) -> void {
        for (const auto& entry : fs::directory_iterator(dir, ec)) {
            if (entry.is_directory() && o.recursive) {
                self(self, entry.path());
            } else if (entry.is_regular_file()) {
                const std::string ext = entry.path().extension().string();
                std::string lower = ext;
                std::transform(lower.begin(), lower.end(), lower.begin(),
                               [](unsigned char c) { return std::tolower(c); });
                if (lower == ".png" || lower == ".jpg" || lower == ".jpeg" ||
                    lower == ".webp") {
                    images.push_back(entry.path());
                }
            }
        }
    };
    collect(collect, fs::path(o.input));
    std::sort(images.begin(), images.end());
    if (images.empty()) {
        uocrcli::RequestResult r;
        r.error = "batch input directory contains no supported images";
        return r;
    }
    nlohmann::json docs = nlohmann::json::array();
    std::size_t idx = 0;
    // Group by parent directory: each subdirectory (or the root itself) is a
    // document; files directly in --input each form their own document when
    // the input is a flat image directory.
    std::map<std::string, std::vector<fs::path>> groups;
    for (const auto& p : images) {
        groups[p.parent_path().string()].push_back(p);
    }
    for (auto& [dir, files] : groups) {
        std::sort(files.begin(), files.end());
        nlohmann::json pages = nlohmann::json::array();
        std::uint32_t pn = 1;
        for (const auto& f : files) {
            pages.push_back({{"page_number", pn++},
                             {"image", f.generic_string()}});
        }
        docs.push_back({{"document_id", "doc-" + std::to_string(idx++)},
                        {"pages", pages}});
    }
    nlohmann::json j;
    j["protocol"] = 1;
    j["request_id"] = uuid4();
    j["operation"] = "batch";
    j["model"] = {{"id", "cli"}, {"path", o.model}, {"tokenizer", o.tokenizer}};
    nlohmann::json opts = nlohmann::json::object();
    opts["profile"] = o.profile;
    if (o.window_pages) opts["window_pages"] = o.window_pages;
    if (o.max_page_tokens) opts["max_page_tokens"] = o.max_page_tokens;
    if (o.max_output_tokens) opts["max_output_tokens"] = o.max_output_tokens;
    if (o.memory_budget) opts["memory_budget_bytes"] = o.memory_budget;
    j["options"] = opts;
    j["documents"] = docs;
    return uocrcli::parse_request(j);
}

uocrcli::RunnerConfig make_config(const Options& o) {
    uocrcli::RunnerConfig c;
    if (o.backend == "metal") c.backend = unlimitedocr::inference::Backend::Metal;
    else if (o.backend == "cpu") c.backend = unlimitedocr::inference::Backend::CPU;
    c.timeout_seconds = o.timeout;
    c.profile = o.profile;
    c.window_pages = static_cast<std::uint32_t>(o.window_pages ? o.window_pages : 1);
    c.max_page_tokens = static_cast<std::uint32_t>(o.max_page_tokens ? o.max_page_tokens : 20000);
    c.max_output_tokens = o.max_output_tokens;
    c.memory_budget_bytes = o.memory_budget;
    c.max_pages = static_cast<std::uint32_t>(o.max_pages);
    return c;
}

int run_processing(const Options& o) {
    int exit_code = uocrcli::OK;
    auto manifest = load_manifest_opt(o, exit_code);
    if (exit_code != uocrcli::OK) return exit_code;

    uocrcli::RequestResult rr;
    if (o.command == Command::Batch) {
        rr = synthesize_batch_request(o);
    } else if (!o.request.empty()) {
        rr = read_request_file(o.request, o);
    } else {
        rr = synthesize_image_request(o);
    }
    if (!rr.ok) {
        print_error(uocrcli::INVALID_REQUEST, "INVALID_REQUEST", rr.error);
        return uocrcli::INVALID_REQUEST;
    }
    // CLI flags refine request options.
    if (o.profile_set) rr.request.options.profile = o.profile;
    if (o.max_tokens) rr.request.options.max_page_tokens =
        static_cast<std::uint32_t>(o.max_tokens);
    if (o.window_pages) rr.request.options.window_pages =
        static_cast<std::uint32_t>(o.window_pages);
    if (o.max_page_tokens) rr.request.options.max_page_tokens =
        static_cast<std::uint32_t>(o.max_page_tokens);
    if (o.max_output_tokens) rr.request.options.max_output_tokens = o.max_output_tokens;
    if (o.memory_budget) rr.request.options.memory_budget_bytes = o.memory_budget;

    // Output destination: events go to --output when given, else stdout.
    std::ofstream file_out;
    std::ostream* event_out = &std::cout;
    if (!o.output.empty() && o.output != "-") {
        file_out.open(o.output, std::ios::binary | std::ios::trunc);
        if (!file_out) {
            print_error(uocrcli::OUTPUT_ERROR, "OUTPUT_ERROR",
                        "cannot open output file: " + o.output);
            return uocrcli::OUTPUT_ERROR;
        }
        event_out = &file_out;
    }

    // For json result-format, buffer events and emit one aggregate object.
    std::ostringstream buffer;
    std::ostream* sink = &buffer;
    const bool aggregate = (o.result_format == "json");
    if (!aggregate) sink = event_out;

    uocrcli::Emitter emitter(rr.request.request_id, *sink);
    uocrcli::RunnerConfig config = make_config(o);
    int rc = uocrcli::run_request(rr.request, config, emitter, std::cerr);

    if (aggregate) {
        nlohmann::json events = nlohmann::json::array();
        std::istringstream lines(buffer.str());
        std::string line;
        while (std::getline(lines, line)) {
            if (line.empty()) continue;
            try { events.push_back(nlohmann::json::parse(line)); }
            catch (...) {}
        }
        nlohmann::json doc;
        doc["protocol"] = 1;
        doc["request_id"] = rr.request.request_id;
        doc["events"] = std::move(events);
        *event_out << doc.dump() << '\n';
    }
    return rc;
}

int run_inspect(const Options& o) {
    int exit_code = uocrcli::OK;
    auto manifest = load_manifest_opt(o, exit_code);
    if (exit_code != uocrcli::OK) return exit_code;
    nlohmann::json m;
    m["id"] = manifest.id;
    m["version"] = manifest.version;
    m["family"] = unlimitedocr::model::family_name(manifest.family);
    m["quantization"] = unlimitedocr::model::quantization_name(manifest.quantization);
    m["weights"] = manifest.weights.generic_string();
    m["tokenizer"] = manifest.tokenizer.generic_string();
    m["configuration"] = manifest.configuration.generic_string();
    m["upstream_repository"] = manifest.upstream_repository;
    m["upstream_revision"] = manifest.upstream_revision;
    m["sha256"] = manifest.sha256;
    m["supports_single_page"] = manifest.supports_single_page;
    m["supports_multi_page"] = manifest.supports_multi_page;
    m["supports_streaming"] = manifest.supports_streaming;
    nlohmann::json out;
    out["protocol"] = 1;
    out["model"] = std::move(m);
    std::cout << out.dump() << '\n';
    return uocrcli::OK;
}

int run(int argc, char* argv[]) {
#ifdef _WIN32
    // wmain already configured binary streams.
#endif
    Options o;
    try {
        o = parse_args(argc, argv);
    } catch (const CliError& e) {
        print_error(uocrcli::CLI_ERROR, "invalid_arguments", e.message);
        return uocrcli::CLI_ERROR;
    }
    if (o.help) {
        std::cout << kUsage;
        return uocrcli::OK;
    }
    if (o.version) {
        std::cout << "{\"protocol\":1,\"version\":\"" << uocrcli::cli_version() << "\"}\n";
        return uocrcli::OK;
    }
    if (o.command == Command::Inspect) return run_inspect(o);
    return run_processing(o);
}

} // namespace

namespace uocrcli {
std::string cli_version() { return component_version; }
} // namespace uocrcli

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    if (_setmode(_fileno(stdout), _O_BINARY) == -1 ||
        _setmode(_fileno(stderr), _O_BINARY) == -1) {
        std::cerr << "failed to configure binary output streams\n";
        return 1;
    }
    std::vector<std::string> arguments;
    arguments.reserve(argc);
    for (int i = 0; i < argc; ++i) {
        const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            argv[i], -1, nullptr, 0, nullptr, nullptr);
        if (size == 0) {
            std::cerr << "{\"protocol\":1,\"error\":{\"code\":\"invalid_arguments\",\"message\":\"invalid UTF-8 argument\"}}\n";
            return uocrcli::CLI_ERROR;
        }
        std::string argument(size, '\0');
        if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
            argv[i], -1, argument.data(), size, nullptr, nullptr) != size) {
            std::cerr << "{\"protocol\":1,\"error\":{\"code\":\"invalid_arguments\",\"message\":\"invalid UTF-8 argument\"}}\n";
            return uocrcli::CLI_ERROR;
        }
        argument.pop_back();
        arguments.push_back(std::move(argument));
    }
    std::vector<char*> pointers;
    pointers.reserve(argc);
    for (auto& argument : arguments) pointers.push_back(argument.data());
    return run(argc, pointers.data());
}
#else
int main(int argc, char* argv[]) {
    return run(argc, argv);
}
#endif
