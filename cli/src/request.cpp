#include "request.hpp"

#include <cctype>
#include <set>

namespace uocrcli {

bool valid_uuid(const std::string& s) {
    // xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx (hex digits, any version/variant)
    if (s.size() != 36) return false;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const char c = s[i];
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (c != '-') return false;
        } else if (!std::isxdigit(static_cast<unsigned char>(c))) {
            return false;
        }
    }
    return true;
}

namespace {

std::string jstr(const nlohmann::json& j, const char* key) {
    if (!j.is_object()) return {};
    auto it = j.find(key);
    if (it == j.end() || !it->is_string()) return {};
    return it->get<std::string>();
}

bool is_uint(const nlohmann::json& j) {
    return j.is_number_unsigned() || (j.is_number_integer() && j.get<long long>() >= 0);
}

std::uint64_t juint(const nlohmann::json& j, std::uint64_t fallback = 0) {
    if (j.is_number_unsigned()) return j.get<std::uint64_t>();
    if (j.is_number_integer() && j.get<long long>() >= 0) return static_cast<std::uint64_t>(j.get<long long>());
    if (j.is_number_float()) {
        const double d = j.get<double>();
        if (d >= 0 && d <= 9.0e18) return static_cast<std::uint64_t>(d);
    }
    return fallback;
}

} // namespace

RequestResult parse_request(const nlohmann::json& j) {
    RequestResult r;
    if (!j.is_object()) {
        r.error = "request must be a JSON object";
        return r;
    }
    auto fail = [&](const std::string& msg) {
        r.error = msg;
        return r;
    };

    auto proto = j.find("protocol");
    if (proto == j.end() || !proto->is_number() || proto->get<int>() != 1) {
        return fail("unsupported or missing protocol version (expected 1)");
    }
    const std::string rid = jstr(j, "request_id");
    if (rid.empty() || !valid_uuid(rid)) {
        return fail("request_id must be a valid UUID");
    }
    const std::string op = jstr(j, "operation");
    static const char* kOps[] = {"parse", "batch", "parse_pages", "stream_pages", "inspect"};
    bool known = false;
    for (auto* o : kOps) if (op == o) known = true;
    if (!known) return fail("unknown operation: " + (op.empty() ? std::string("<missing>") : op));

    Request req;
    req.request_id = rid;
    req.operation = op;

    auto model = j.find("model");
    if (model == j.end() || !model->is_object()) {
        return fail("model object is required");
    }
    req.model_id = jstr(*model, "id");
    req.model_path = jstr(*model, "path");
    req.tokenizer_path = jstr(*model, "tokenizer");
    if (req.model_id.empty()) return fail("model.id is required");
    if (req.model_path.empty()) return fail("model.path is required");
    if (req.tokenizer_path.empty()) return fail("model.tokenizer is required");

    if (auto opts = j.find("options"); opts != j.end()) {
        if (!opts->is_object()) return fail("options must be an object");
        req.options.profile = jstr(*opts, "profile");
        if (auto it = opts->find("max_page_tokens"); it != opts->end()) {
            req.options.max_page_tokens = static_cast<std::uint32_t>(juint(*it, 0));
        }
        if (auto it = opts->find("max_output_tokens"); it != opts->end()) {
            req.options.max_output_tokens = juint(*it, 0);
        }
        if (auto it = opts->find("window_pages"); it != opts->end()) {
            req.options.window_pages = static_cast<std::uint32_t>(juint(*it, 0));
        }
        if (auto it = opts->find("memory_budget_bytes"); it != opts->end()) {
            req.options.memory_budget_bytes = juint(*it, 0);
        }
        if (auto it = opts->find("temperature"); it != opts->end() && it->is_number()) {
            req.options.temperature = it->get<double>();
        }
        req.options.backend = jstr(*opts, "backend");
        if (auto it = opts->find("threads"); it != opts->end()) {
            req.options.threads = static_cast<std::uint32_t>(juint(*it, 0));
        }
    }
    if (req.options.max_page_tokens > 20000) {
        return fail("options.max_page_tokens must be in [1, 20000]");
    }

    auto docs = j.find("documents");
    if (docs == j.end() || !docs->is_array()) {
        return fail("documents must be an array");
    }
    std::set<std::string> seen_ids;
    for (const auto& d : *docs) {
        if (!d.is_object()) return fail("each document must be an object");
        DocumentInput doc;
        doc.document_id = jstr(d, "document_id");
        if (doc.document_id.empty()) return fail("document_id is required");
        if (!seen_ids.insert(doc.document_id).second) {
            return fail("duplicate document_id: " + doc.document_id);
        }
        auto pages = d.find("pages");
        if (pages == d.end() || !pages->is_array() || pages->empty()) {
            return fail("document '" + doc.document_id + "' requires a nonempty pages array");
        }
        std::uint32_t expected = 1;
        for (const auto& p : *pages) {
            if (!p.is_object()) return fail("each page must be an object");
            PageInput pi;
            auto pn = p.find("page_number");
            if (pn == p.end() || !is_uint(*pn)) {
                return fail("page_number must be a positive integer");
            }
            pi.page_number = static_cast<std::uint32_t>(juint(*pn));
            if (pi.page_number != expected) {
                return fail("page numbers must start at 1 and increase by 1");
            }
            pi.image = jstr(p, "image");
            if (pi.image.empty()) return fail("page image path is required");
            ++expected;
            doc.pages.push_back(std::move(pi));
        }
        req.documents.push_back(std::move(doc));
    }
    if (req.documents.empty() && op != "inspect") {
        return fail("documents must not be empty");
    }
    r.ok = true;
    r.request = std::move(req);
    return r;
}

} // namespace uocrcli
