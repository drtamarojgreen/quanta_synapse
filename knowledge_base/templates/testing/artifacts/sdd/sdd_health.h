#pragma once
// sdd_health.h: shared code for SDD health cards.
//
// A health card measures one property of the codebase (placeholder markers,
// hard-coded values, source length, assertion strength, error handling),
// prints what it measured as "key = value" lines and scores it from 0 to 100.
// It does not decide pass or fail: card_runner compares the reported values
// with the @Results conditions, whose thresholds come from the card's facts
// file (facts/<name>.facts).
//
// Facts: card_runner passes the facts file and situation in SDD_FACTS_FILE and
// SDD_SITUATION. Run by hand, a card reads facts/<its file> in situation
// Default. Any fact can be overridden with an environment variable
// SDD_FACT_<key> (the self-test card uses this to point cards at fixtures).
//
// Exit status: 0 when the card measured, 2 when it could not (missing fact,
// scan root or files); card_runner reports the latter as a failure, so a
// misconfigured card never passes vacuously.

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace health {

namespace fs = std::filesystem;

inline std::string trim(const std::string& s) {
    auto start = s.find_first_not_of(" \t\r\n");
    if (start == std::string::npos) return "";
    auto end = s.find_last_not_of(" \t\r\n");
    return s.substr(start, end - start + 1);
}

// Splits on whitespace, or on sep when one is given.
inline std::vector<std::string> split(const std::string& s, char sep = 0) {
    std::vector<std::string> out;
    if (sep == 0) {
        std::istringstream in(s);
        std::string w;
        while (in >> w) out.push_back(w);
        return out;
    }
    std::string part;
    std::istringstream in(s);
    while (std::getline(in, part, sep)) {
        part = trim(part);
        if (!part.empty()) out.push_back(part);
    }
    return out;
}

inline std::string format(double v) {
    std::ostringstream out;
    out << std::fixed << std::setprecision(1) << v;
    return out.str();
}

// Facts of one situation of a facts file ("Situation: <name>" blocks of
// "Is <key> = <value>" lines; # starts a comment line).
class Facts {
public:
    explicit Facts(const std::string& default_file) {
        const char* file = std::getenv("SDD_FACTS_FILE");
        const char* sit = std::getenv("SDD_SITUATION");
        path_ = file && *file ? std::string(file) : "facts/" + default_file;
        situation_ = sit && *sit ? std::string(sit) : "Default";
        std::ifstream in(path_);
        if (!in) throw std::runtime_error("cannot open facts file " + path_);
        std::string current = "Default", line;
        bool found = false;
        while (std::getline(in, line)) {
            std::string t = trim(line);
            if (t.empty() || t[0] == '#') continue;
            if (t.rfind("Situation:", 0) == 0) {
                current = trim(t.substr(10));
                found = found || current == situation_;
                continue;
            }
            if (current != situation_) continue;
            size_t sp = t.find(' '), eq = t.find('=');
            if (sp == std::string::npos || eq == std::string::npos || eq < sp) continue;
            values_[trim(t.substr(sp + 1, eq - sp - 1))] = trim(t.substr(eq + 1));
        }
        if (!found) throw std::runtime_error("situation " + situation_ + " is not in " + path_);
    }

    bool has(const std::string& key) const {
        return std::getenv(("SDD_FACT_" + key).c_str()) != nullptr || values_.count(key) > 0;
    }
    std::string get(const std::string& key) const {
        if (const char* env = std::getenv(("SDD_FACT_" + key).c_str())) return env;
        auto it = values_.find(key);
        if (it == values_.end()) throw std::runtime_error("fact " + key + " is not in " + path_);
        return it->second;
    }
    std::string get(const std::string& key, const std::string& fallback) const {
        return has(key) ? get(key) : fallback;
    }
    double number(const std::string& key) const {
        const std::string v = get(key);
        try {
            return std::stod(v);
        } catch (const std::exception&) {
            throw std::runtime_error("fact " + key + " = " + v + " is not a number");
        }
    }
    double number(const std::string& key, double fallback) const { return has(key) ? number(key) : fallback; }
    std::vector<std::string> list(const std::string& key, char sep = 0) const {
        return has(key) ? split(get(key), sep) : std::vector<std::string>{};
    }
    const std::string& path() const { return path_; }

private:
    std::string path_, situation_;
    std::map<std::string, std::string> values_;
};

struct SourceFile {
    std::string rel;  // path relative to the repository root
    std::string ext;  // extension with dot, or the file name for Makefile-like files
    std::vector<std::string> lines;
};

// Reads the files selected by the facts repo_root (default ../../..), roots,
// extensions, skip_dirs, exclude (path substrings) and name_pattern (regex on
// the file name, optional). A missing root is an error, never an empty scan.
inline std::vector<SourceFile> scan(const Facts& f) {
    const fs::path repo = f.get("repo_root", "../../..");
    const auto roots = f.list("roots");
    const auto exts = f.list("extensions");
    const auto skip_list = f.list("skip_dirs");
    const std::set<std::string> skip(skip_list.begin(), skip_list.end());
    const auto exclude = f.list("exclude");
    const bool by_name = f.has("name_pattern");
    const std::regex name_re(by_name ? f.get("name_pattern") : ".*");
    if (roots.empty()) throw std::runtime_error("fact roots lists no directories");

    auto wanted = [&](const fs::path& p) {
        std::string ext = p.extension().string();
        if (ext.empty()) ext = p.filename().string();
        if (!exts.empty() && std::find(exts.begin(), exts.end(), ext) == exts.end()) return false;
        if (by_name && !std::regex_search(p.filename().string(), name_re)) return false;
        const std::string rel = fs::relative(p, repo).generic_string();
        for (const auto& e : exclude)
            if (rel.find(e) != std::string::npos) return false;
        return true;
    };
    std::vector<fs::path> paths;
    for (const auto& root : roots) {
        const fs::path dir = repo / root;
        if (!fs::exists(dir)) throw std::runtime_error("scan root " + dir.string() + " does not exist");
        if (fs::is_regular_file(dir)) {
            if (wanted(dir)) paths.push_back(dir);
            continue;
        }
        for (auto it = fs::recursive_directory_iterator(dir); it != fs::recursive_directory_iterator(); ++it) {
            if (it->is_directory() && skip.count(it->path().filename().string())) {
                it.disable_recursion_pending();
                continue;
            }
            if (it->is_regular_file() && wanted(it->path())) paths.push_back(it->path());
        }
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());

    std::vector<SourceFile> files;
    for (const auto& p : paths) {
        std::ifstream in(p, std::ios::binary);
        std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (content.find('\0') != std::string::npos) continue;  // binary file
        SourceFile sf;
        sf.rel = fs::relative(p, repo).generic_string();
        sf.ext = p.extension().string().empty() ? p.filename().string() : p.extension().string();
        std::istringstream lines(content);
        std::string line;
        while (std::getline(lines, line)) sf.lines.push_back(line);
        files.push_back(std::move(sf));
    }
    return files;
}

// Comment prefixes by file type, for skipping comment lines.
inline bool is_comment(const SourceFile& f, const std::string& trimmed) {
    static const std::set<std::string> hash = {".py", ".sh", ".bash", ".rb", ".pl", ".yml", ".yaml", ".toml",
                                               ".conf", ".cfg", ".mk", "Makefile", ".r", ".R"};
    static const std::set<std::string> dashes = {".sql", ".tissql", ".lua", ".hs"};
    if (trimmed.empty()) return false;
    if (hash.count(f.ext)) return trimmed[0] == '#';
    if (dashes.count(f.ext)) return trimmed.rfind("--", 0) == 0;
    if (f.ext == ".php" && trimmed[0] == '#') return true;
    return trimmed.rfind("//", 0) == 0 || trimmed.rfind("/*", 0) == 0 || trimmed[0] == '*';
}

inline size_t code_lines(const std::vector<SourceFile>& files) {
    size_t n = 0;
    for (const auto& f : files)
        for (const auto& l : f.lines)
            if (!trim(l).empty()) ++n;
    return n;
}

// 100 while findings per 1000 lines stay at or below `full`, falling linearly
// to 0 at `zero`.
inline double density_score(double findings, size_t lines, double full, double zero) {
    if (zero <= full) throw std::runtime_error("zero_score_density must exceed full_score_density");
    const double density = lines ? findings * 1000.0 / static_cast<double>(lines) : 0.0;
    if (density <= full) return 100.0;
    if (density >= zero) return 0.0;
    return 100.0 * (zero - density) / (zero - full);
}

// Collects results and the worst findings (printed as "# " lines, so they
// never look like results).
class Report {
public:
    explicit Report(size_t max_details) : max_details_(max_details) {}
    void value(const std::string& key, double v, bool integer = false) {
        std::cout << key << " = " << (integer ? std::to_string(static_cast<long long>(v)) : format(v)) << "\n";
    }
    void count(const std::string& key, size_t v) { std::cout << key << " = " << v << "\n"; }
    void finding(const std::string& text) {
        ++total_;
        if (details_.size() < max_details_) details_.push_back(text);
    }
    void note(const std::string& text) { notes_.push_back(text); }
    void flush() {
        for (const auto& n : notes_) std::cout << "# " << n << "\n";
        for (const auto& d : details_) std::cout << "# " << d << "\n";
        if (total_ > details_.size())
            std::cout << "# ... and " << (total_ - details_.size()) << " more (raise max_details to list them)\n";
    }

private:
    size_t max_details_, total_ = 0;
    std::vector<std::string> details_, notes_;
};

inline std::string excerpt(const std::string& line) {
    std::string t = trim(line);
    return t.size() > 100 ? t.substr(0, 97) + "..." : t;
}

// Runs a card's measurement: checks the card name, loads its facts and turns
// configuration errors into exit status 2 with the reason.
inline int run_card(int argc, char** argv, const std::string& name, const std::string& facts_file,
                    const std::function<void(const Facts&, Report&)>& measure) {
    if (argc < 2 || name != argv[1]) {
        std::cerr << "unknown card: " << (argc < 2 ? "(none)" : argv[1]) << " (this program runs " << name << ")\n";
        return 2;
    }
    try {
        Facts facts(facts_file);
        Report report(static_cast<size_t>(facts.number("max_details", 10)));
        measure(facts, report);
        report.flush();
        return 0;
    } catch (const std::exception& e) {
        std::cout << "# cannot measure: " << e.what() << "\n";
        return 2;
    }
}

}  // namespace health
