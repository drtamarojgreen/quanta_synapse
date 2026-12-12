#include "knowledge_base/Schema.h"

#include <algorithm>
#include <cctype>
#include <ctime>

namespace quanta::kb::schema {

namespace {

constexpr int kPriorityRule = 9;
constexpr int kPriorityInstruction = 7;
constexpr int kPriorityGuideline = 5;
constexpr int kPrioritySuggestion = 3;
constexpr size_t kTimestampBufferSize = 32;
constexpr unsigned char kAsciiLimit = 0x80;

}  // namespace

int defaultPriority(const std::string& kind) {
    if (kind == "rule") return kPriorityRule;
    if (kind == "instruction") return kPriorityInstruction;
    if (kind == "guideline") return kPriorityGuideline;
    return kPrioritySuggestion;
}

bool isEntryKind(const std::string& kind) {
    return std::find(kEntryKinds.begin(), kEntryKinds.end(), kind) != kEntryKinds.end();
}

bool isTaskOutcome(const std::string& outcome) {
    return std::find(kTaskOutcomes.begin(), kTaskOutcomes.end(), outcome) != kTaskOutcomes.end();
}

std::string utcNow() {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
    gmtime_r(&t, &tm);
    char buf[kTimestampBufferSize];
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
    return buf;
}

std::string normalizeTag(const std::string& tag) {
    // strip surrounding whitespace
    size_t b = tag.find_first_not_of(" \t\r\n");
    size_t e = tag.find_last_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    std::string out;
    for (char ch : tag.substr(b, e - b + 1)) {
        unsigned char c = static_cast<unsigned char>(ch);
        if (c == ' ') c = '-';
        c = static_cast<unsigned char>(std::tolower(c));
        if (std::isalnum(c) || c == '_' || c == '.' || c == '+' || c == '#' || c == '-') {
            if (c < kAsciiLimit) out += static_cast<char>(c);
        }
    }
    return out;
}

std::vector<std::string> normalizeTags(const std::vector<std::string>& tags) {
    std::vector<std::string> out;
    for (const auto& raw : tags) {
        // Accept comma-separated values inside a single tag string too.
        size_t start = 0;
        while (start <= raw.size()) {
            size_t comma = raw.find(',', start);
            std::string part = raw.substr(start, comma == std::string::npos ? std::string::npos
                                                                           : comma - start);
            std::string n = normalizeTag(part);
            if (!n.empty() && std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
    }
    return out;
}

std::string encodeTags(const std::vector<std::string>& tags) {
    auto norm = normalizeTags(tags);
    if (norm.empty()) return "";
    std::string out = ",";
    for (const auto& t : norm) out += t + ",";
    return out;
}

std::vector<std::string> decodeTags(const std::string& encoded) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start < encoded.size()) {
        size_t comma = encoded.find(',', start);
        if (comma == std::string::npos) comma = encoded.size();
        if (comma > start) out.push_back(encoded.substr(start, comma - start));
        start = comma + 1;
    }
    return out;
}

}  // namespace quanta::kb::schema
