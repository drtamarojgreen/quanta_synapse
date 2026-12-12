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
        while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            sf.lines.push_back(line);
        }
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

// Removes string literal contents so tokens inside quotes are not counted.
inline std::string strip_strings(const std::string& line) {
    std::string out;
    char quote = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (quote) {
            if (c == '\\') ++i;
            else if (c == quote) { quote = 0; out += c; }
            continue;
        }
        if (c == '"' || c == '\'') quote = c;
        out += c;
    }
    return out;
}

// Removes a trailing comment from a line whose strings were already stripped.
inline std::string strip_comment(const std::string& code, const std::string& ext) {
    size_t cut = std::string::npos;
    if (ext == ".py" || ext == ".sh" || ext == ".bash" || ext == ".rb" || ext == ".pl" || ext == "Makefile") {
        cut = code.find('#');
    } else if (ext == ".sql" || ext == ".tissql" || ext == ".lua" || ext == ".hs") {
        cut = code.find("--");
    } else {
        cut = code.find("//");
        if (ext == ".php") {
            size_t h = code.find('#');
            if (h != std::string::npos && (cut == std::string::npos || h < cut)) cut = h;
        }
    }
    return cut == std::string::npos ? code : code.substr(0, cut);
}

inline bool is_cpp_ext(const std::string& ext) {
    return ext == ".cpp" || ext == ".cc" || ext == ".c" || ext == ".h" || ext == ".hpp" || ext == ".cxx";
}

inline bool is_indent_lang(const std::string& ext) {
    return ext == ".py";
}

// Tracks multi-line Python docstrings, C++ raw string literals and /* ... */ block comments.
class BlockTracker {
public:
    explicit BlockTracker(const std::string& ext) : ext_(ext), cpp_(is_cpp_ext(ext)) {}

    // Advances state for one line and returns true when the line is inside a literal/block comment.
    bool consume(const std::string& line) {
        bool skipped = in_docstring_ || !raw_close_.empty() || in_block_comment_;
        if (ext_ == ".py") {
            size_t quotes = 0;
            for (const char* tq : {"\"\"\"", "'''"})
                for (size_t p = line.find(tq); p != std::string::npos; p = line.find(tq, p + 3)) ++quotes;
            if (quotes > 0) skipped = true;
            if (quotes % 2 == 1) in_docstring_ = !in_docstring_;
            return skipped;
        }
        if (cpp_) {
            if (!raw_close_.empty()) {
                if (line.find(raw_close_) != std::string::npos) raw_close_.clear();
                return true;
            }
            static const std::regex raw_open("R\"([^ ()\\\\]{0,16})\\(");
            std::smatch rm;
            if (std::regex_search(line, rm, raw_open)) {
                const std::string close = ")" + rm[1].str() + "\"";
                if (line.find(close, static_cast<size_t>(rm.position(0) + rm.length(0))) == std::string::npos) {
                    raw_close_ = close;
                    return true;
                }
            }
        }
        if (ext_ != ".sh" && ext_ != ".bash" && ext_ != ".rb") {
            const std::string stripped = strip_strings(line);
            if (in_block_comment_) {
                if (stripped.find("*/") != std::string::npos) in_block_comment_ = false;
                return true;
            }
            size_t open = stripped.find("/*");
            if (open != std::string::npos && stripped.find("*/", open + 2) == std::string::npos) {
                size_t line_comment = stripped.find("//");
                if (line_comment == std::string::npos || open < line_comment) {
                    in_block_comment_ = true;
                    return trim(stripped.substr(0, open)).empty();
                }
            }
        }
        return skipped;
    }

private:
    std::string ext_, raw_close_;
    bool cpp_ = false, in_docstring_ = false, in_block_comment_ = false;
};

struct FunctionSpan {
    std::string name;
    size_t start_line = 0;  // 1-based
    size_t end_line = 0;    // 1-based inclusive
    size_t body_lines = 0;  // non-empty code lines inside the function
    size_t params = 0;
};

inline size_t indent_width_of(const std::string& line, size_t tab_width = 4) {
    size_t cols = 0;
    for (char c : line) {
        if (c == ' ') ++cols;
        else if (c == '\t') cols += tab_width;
        else break;
    }
    return cols;
}

inline size_t count_params(const std::string& raw) {
    const std::string inner = trim(raw);
    if (inner.empty() || inner == "void") return 0;
    int depth = 0;
    size_t count = 0;
    std::string current;
    auto push = [&]() {
        const std::string p = trim(current);
        if (!p.empty() && p != "self" && p != "cls" && p != "void") ++count;
        current.clear();
    };
    for (char c : inner) {
        if (c == '(' || c == '[' || c == '{' || c == '<') { ++depth; current += c; }
        else if (c == ')' || c == ']' || c == '}' || c == '>') { if (depth > 0) --depth; current += c; }
        else if (c == ',' && depth == 0) push();
        else current += c;
    }
    push();
    return count;
}

// Extracts top-level and method function spans across Python, Ruby and brace-delimited languages.
inline std::vector<FunctionSpan> extract_functions(const SourceFile& file) {
    std::vector<FunctionSpan> out;
    const auto& L = file.lines;
    const size_t n = L.size();
    static const std::set<std::string> control_words = {
        "if", "else", "for", "while", "switch", "catch", "do", "try", "return", "sizeof", "alignof",
        "decltype", "static_assert", "elif", "except", "with", "assert", "class", "struct", "enum",
        "namespace", "union", "typedef", "using", "case", "default", "when", "match", "synchronized"
    };
    if (file.ext == ".py") {
        static const std::regex py_def("^([ \\t]*)(?:async\\s+)?def\\s+([A-Za-z_][A-Za-z0-9_]*)\\s*\\((.*)$");
        BlockTracker tracker(file.ext);
        for (size_t i = 0; i < n; ++i) {
            if (tracker.consume(L[i])) continue;
            std::smatch m;
            if (!std::regex_search(L[i], m, py_def)) continue;
            const size_t base_indent = indent_width_of(L[i]);
            std::string sig = m[3].str();
            size_t sig_end = i;
            int parens = 1;
            auto scan_parens = [&](const std::string& s) {
                std::string stripped = strip_comment(strip_strings(s), file.ext);
                for (char c : stripped) {
                    if (c == '(') ++parens;
                    else if (c == ')') { --parens; if (parens == 0) return true; }
                }
                return false;
            };
            if (!scan_parens(sig)) {
                for (size_t k = i + 1; k < n && parens > 0; ++k) {
                    sig += " " + trim(L[k]);
                    sig_end = k;
                    if (scan_parens(L[k])) break;
                }
            }
            size_t close_pos = sig.rfind(')');
            std::string param_str = close_pos == std::string::npos ? "" : sig.substr(0, close_pos);
            size_t end_i = sig_end, body = 0;
            BlockTracker inner(file.ext);
            for (size_t j = sig_end + 1; j < n; ++j) {
                const std::string t = trim(L[j]);
                if (t.empty()) continue;
                if (indent_width_of(L[j]) <= base_indent) break;
                end_i = j;
                if (!inner.consume(L[j]) && !is_comment(file, t)) ++body;
            }
            out.push_back({m[2].str(), i + 1, end_i + 1, body + (sig_end - i + 1), count_params(param_str)});
        }
        return out;
    }
    if (file.ext == ".rb") {
        static const std::regex rb_def("^([ \\t]*)def\\s+([A-Za-z0-9_?.!=]+)(?:\\s*\\(([^)]*)\\))?");
        for (size_t i = 0; i < n; ++i) {
            std::smatch m;
            if (!std::regex_search(L[i], m, rb_def)) continue;
            const size_t base_indent = indent_width_of(L[i]);
            size_t end_i = i, body = 1;
            for (size_t j = i + 1; j < n; ++j) {
                const std::string t = trim(L[j]);
                if (t.empty() || is_comment(file, t)) continue;
                end_i = j;
                ++body;
                if (t == "end" && indent_width_of(L[j]) <= base_indent) break;
            }
            out.push_back({m[2].str(), i + 1, end_i + 1, body, count_params(m[3].str())});
        }
        return out;
    }
    // Brace-delimited languages (C/C++/Java/Go/JS/TS/Rust/PHP/C#/Kotlin/Swift)
    static const std::regex fn_head("([A-Za-z_~][A-Za-z0-9_:]*)\\s*\\(");
    BlockTracker tracker(file.ext);
    for (size_t i = 0; i < n; ++i) {
        if (tracker.consume(L[i])) continue;
        const std::string t = trim(L[i]);
        if (t.empty() || is_comment(file, t) || t[0] == '#') continue;
        const std::string code0 = strip_comment(strip_strings(L[i]), file.ext);
        if (code0.find('=') != std::string::npos && code0.find("=>") == std::string::npos &&
            code0.find("operator") == std::string::npos && code0.find('(') > code0.find('=')) continue;
        std::smatch m;
        if (!std::regex_search(code0, m, fn_head)) continue;
        std::string name = m[1].str();
        size_t col = name.rfind("::");
        std::string short_name = col == std::string::npos ? name : name.substr(col + 2);
        if (control_words.count(short_name)) continue;
        // Collect signature through matching ')' and check for opening '{' before ';'.
        std::string sig = code0.substr(static_cast<size_t>(m.position(0) + m.length(0)));
        int parens = 1;
        size_t sig_line = i;
        std::string param_str;
        bool closed = false;
        std::string after_paren;
        auto scan_sig = [&](const std::string& s) {
            for (size_t p = 0; p < s.size(); ++p) {
                if (s[p] == '(') { ++parens; param_str += s[p]; }
                else if (s[p] == ')') {
                    --parens;
                    if (parens == 0) { closed = true; after_paren = s.substr(p + 1); return; }
                    param_str += s[p];
                } else {
                    param_str += s[p];
                }
            }
        };
        scan_sig(sig);
        for (size_t k = i + 1; !closed && k < n && k <= i + 8; ++k) {
            sig_line = k;
            scan_sig(" " + strip_comment(strip_strings(L[k]), file.ext));
        }
        if (!closed) continue;
        // Look for '{' before ';' on sig_line or next 2 lines (e.g. C++ initializer list / const).
        size_t brace_line = sig_line;
        int depth = 0;
        bool opened = false, aborted = false;
        auto scan_open = [&](const std::string& s) {
            for (char c : s) {
                if (c == ';' && !opened) { aborted = true; return; }
                if (c == '{') { ++depth; opened = true; }
                else if (c == '}' && opened) --depth;
            }
        };
        scan_open(after_paren);
        for (size_t k = sig_line + 1; !opened && !aborted && k < n && k <= sig_line + 4; ++k) {
            brace_line = k;
            scan_open(strip_comment(strip_strings(L[k]), file.ext));
        }
        if (!opened || aborted) continue;
        size_t end_i = brace_line, body = brace_line - i + 1;
        BlockTracker inner(file.ext);
        for (size_t j = brace_line + 1; depth > 0 && j < n; ++j) {
            if (inner.consume(L[j])) continue;
            const std::string tj = trim(L[j]);
            if (tj.empty() || is_comment(file, tj)) continue;
            ++body;
            end_i = j;
            const std::string cj = strip_comment(strip_strings(L[j]), file.ext);
            for (char c : cj) {
                if (c == '{') ++depth;
                else if (c == '}') --depth;
            }
        }
        out.push_back({name, i + 1, end_i + 1, body, count_params(param_str)});
        if (end_i > i) i = end_i;
    }
    return out;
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
