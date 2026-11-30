#include "shaderpreprocessor.h"

#include <cstdint>
#include <cstdlib>
#include <deque>
#include <map>
#include <unordered_map>
#include <unordered_set>

namespace {

struct Fail { std::string message; };
struct NeedMore {};

struct Macro {
    bool function = false;
    std::vector<std::string> params;
    std::string body;
};

bool identStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool identChar(char c) { return identStart(c) || digit(c); }
bool space(char c) { return c == ' ' || c == '\t'; }

std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (space(s[a]) || s[a] == '\n')) ++a;
    while (b > a && (space(s[b - 1]) || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

// Removes comments and joins backslash continuations. Newlines inside block
// comments are kept so the line structure of directives is preserved.
std::string stripComments(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '\r') { ++i; continue; }
        if (c == '\\' && i + 1 < s.size() && (s[i + 1] == '\n' || (s[i + 1] == '\r' && i + 2 < s.size() && s[i + 2] == '\n'))) {
            i += s[i + 1] == '\n' ? 2 : 3;
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') {
            while (i < s.size() && s[i] != '\n') ++i;
            continue;
        }
        if (c == '/' && i + 1 < s.size() && s[i + 1] == '*') {
            i += 2;
            while (i < s.size() && !(s[i] == '*' && i + 1 < s.size() && s[i + 1] == '/')) {
                if (s[i] == '\n') out += '\n';
                ++i;
            }
            i = i < s.size() ? i + 2 : i;
            out += ' ';
            continue;
        }
        out += c;
        ++i;
    }
    return out;
}

std::vector<std::string> splitLines(const std::string &s) {
    std::vector<std::string> lines;
    size_t a = 0;
    while (a <= s.size()) {
        size_t b = s.find('\n', a);
        if (b == std::string::npos) b = s.size();
        lines.push_back(s.substr(a, b - a));
        a = b + 1;
    }
    return lines;
}

// A preprocessing number: digits, letters, dots, and exponent signs.
size_t numberEnd(const std::string &s, size_t i) {
    size_t j = i;
    while (j < s.size() && (identChar(s[j]) || s[j] == '.' ||
                            ((s[j] == '+' || s[j] == '-') && (s[j - 1] == 'e' || s[j - 1] == 'E') && j > i &&
                             !(s[i] == '0' && i + 1 < s.size() && (s[i + 1] == 'x' || s[i + 1] == 'X')))))
        ++j;
    return j;
}
bool numberStart(const std::string &s, size_t i) {
    return digit(s[i]) || (s[i] == '.' && i + 1 < s.size() && digit(s[i + 1]));
}

// s[open] is '('. Splits top-level comma-separated arguments.
bool parseArgs(const std::string &s, size_t open, std::vector<std::string> &args, size_t &close) {
    int depth = 0;
    size_t start = open + 1;
    args.clear();
    for (size_t i = open; i < s.size(); ++i) {
        char c = s[i];
        if (c == '(' || c == '[' || c == '{') ++depth;
        else if (c == ')' || c == ']' || c == '}') {
            if (--depth == 0) {
                std::string last = trim(s.substr(start, i - start));
                if (!args.empty() || !last.empty()) args.push_back(last);
                close = i;
                return true;
            }
        } else if (c == ',' && depth == 1) {
            args.push_back(trim(s.substr(start, i - start)));
            start = i + 1;
        }
    }
    return false;
}

// Replaces parameters in a macro body. A "##" next to a parameter pastes the
// raw argument; any other "##" is left for a later expansion or final emission.
std::string substitute(const Macro &m, const std::vector<std::string> &raw, const std::vector<std::string> &expanded) {
    struct Piece { std::string text; int param; bool paste; };
    std::vector<Piece> pieces;
    const std::string &b = m.body;
    for (size_t i = 0; i < b.size();) {
        if (identStart(b[i])) {
            size_t j = i;
            while (j < b.size() && identChar(b[j])) ++j;
            std::string id = b.substr(i, j - i);
            int param = -1;
            for (size_t p = 0; p < m.params.size(); ++p)
                if (m.params[p] == id) param = int(p);
            pieces.push_back({id, param, false});
            i = j;
        } else if (numberStart(b, i)) {
            size_t j = numberEnd(b, i);
            pieces.push_back({b.substr(i, j - i), -1, false});
            i = j;
        } else if (b[i] == '#' && i + 1 < b.size() && b[i + 1] == '#') {
            pieces.push_back({"##", -1, true});
            i += 2;
        } else if (space(b[i])) {
            size_t j = i;
            while (j < b.size() && space(b[j])) ++j;
            pieces.push_back({b.substr(i, j - i), -2, false});
            i = j;
        } else {
            pieces.push_back({std::string(1, b[i]), -1, false});
            ++i;
        }
    }
    auto neighbour = [&](size_t i, int step) -> int {
        for (long j = long(i) + step; j >= 0 && j < long(pieces.size()); j += step)
            if (pieces[j].param != -2) return int(j);
        return -1;
    };
    std::vector<bool> drop(pieces.size(), false), useRaw(pieces.size(), false);
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (!pieces[i].paste) continue;
        int l = neighbour(i, -1), r = neighbour(i, 1);
        bool lp = l >= 0 && pieces[l].param >= 0, rp = r >= 0 && pieces[r].param >= 0;
        if (!lp && !rp) continue;
        drop[i] = true;
        for (int j = l + 1; l >= 0 && j < int(i); ++j) drop[j] = true;
        for (int j = int(i) + 1; r >= 0 && j < r; ++j) drop[j] = true;
        if (lp) useRaw[l] = true;
        if (rp) useRaw[r] = true;
    }
    std::string out;
    for (size_t i = 0; i < pieces.size(); ++i) {
        if (drop[i]) continue;
        const auto &p = pieces[i];
        if (p.param >= 0) out += useRaw[i] ? raw[p.param] : expanded[p.param];
        else out += p.text;
    }
    return out;
}

std::string pasteRemaining(const std::string &s) {
    if (s.find("##") == std::string::npos) return s;
    std::string out;
    for (size_t i = 0; i < s.size();) {
        size_t j = i;
        while (j < s.size() && space(s[j])) ++j;
        if (j + 1 < s.size() && s[j] == '#' && s[j + 1] == '#') {
            j += 2;
            while (j < s.size() && space(s[j])) ++j;
            i = j;
            continue;
        }
        out += s[i++];
    }
    return out;
}

class Evaluator {
public:
    explicit Evaluator(const std::string &text) : s(text) {}
    int64_t run() {
        int64_t v = ternary();
        skip();
        if (i != s.size()) throw Fail{"unexpected text in #if expression: " + s};
        return v;
    }
private:
    const std::string &s;
    size_t i = 0;
    void skip() { while (i < s.size() && space(s[i])) ++i; }
    bool eat(const char *op) {
        skip();
        size_t n = 0;
        while (op[n]) ++n;
        if (s.compare(i, n, op) != 0) return false;
        i += n;
        return true;
    }
    bool peek(const char *op) { size_t save = i; bool r = eat(op); i = save; return r; }
    int64_t primary() {
        skip();
        if (i >= s.size()) throw Fail{"incomplete #if expression: " + s};
        if (eat("(")) {
            int64_t v = ternary();
            if (!eat(")")) throw Fail{"missing ')' in #if expression: " + s};
            return v;
        }
        if (numberStart(s, i)) {
            size_t j = numberEnd(s, i);
            std::string n = s.substr(i, j - i);
            i = j;
            if (n.find('.') != std::string::npos || (n.find_first_of("eE") != std::string::npos && n.compare(0, 2, "0x") && n.compare(0, 2, "0X")))
                return int64_t(strtod(n.c_str(), nullptr));
            return int64_t(strtoull(n.c_str(), nullptr, 0));
        }
        if (identStart(s[i])) {
            size_t j = i;
            while (j < s.size() && identChar(s[j])) ++j;
            std::string id = s.substr(i, j - i);
            i = j;
            return id == "true" ? 1 : 0; // undefined identifiers evaluate to 0
        }
        throw Fail{"cannot evaluate #if expression: " + s};
    }
    int64_t unary() {
        if (eat("!")) return !unary();
        if (eat("-")) return -unary();
        if (eat("+")) return unary();
        if (eat("~")) return ~unary();
        return primary();
    }
    int64_t mul() {
        int64_t v = unary();
        for (;;) {
            if (eat("*")) v *= unary();
            else if (peek("/") ) { eat("/"); int64_t d = unary(); v = d ? v / d : 0; }
            else if (eat("%")) { int64_t d = unary(); v = d ? v % d : 0; }
            else return v;
        }
    }
    int64_t add() {
        int64_t v = mul();
        for (;;) {
            if (eat("+")) v += mul();
            else if (eat("-")) v -= mul();
            else return v;
        }
    }
    int64_t shift() {
        int64_t v = add();
        for (;;) {
            if (eat("<<")) v <<= (add() & 63);
            else if (eat(">>")) v >>= (add() & 63);
            else return v;
        }
    }
    int64_t rel() {
        int64_t v = shift();
        for (;;) {
            if (eat("<=")) v = v <= shift();
            else if (eat(">=")) v = v >= shift();
            else if (!peek("<<") && eat("<")) v = v < shift();
            else if (!peek(">>") && eat(">")) v = v > shift();
            else return v;
        }
    }
    int64_t eq() {
        int64_t v = rel();
        for (;;) {
            if (eat("==")) v = v == rel();
            else if (eat("!=")) v = v != rel();
            else return v;
        }
    }
    int64_t band() {
        int64_t v = eq();
        while (!peek("&&") && eat("&")) v &= eq();
        return v;
    }
    int64_t bxor() {
        int64_t v = band();
        while (eat("^")) v ^= band();
        return v;
    }
    int64_t bor() {
        int64_t v = bxor();
        while (!peek("||") && eat("|")) v |= bxor();
        return v;
    }
    int64_t land() {
        int64_t v = bor();
        while (eat("&&")) { int64_t r = bor(); v = v && r; }
        return v;
    }
    int64_t lor() {
        int64_t v = land();
        while (eat("||")) { int64_t r = land(); v = v || r; }
        return v;
    }
    int64_t ternary() {
        int64_t c = lor();
        if (!eat("?")) return c;
        int64_t a = ternary();
        if (!eat(":")) throw Fail{"missing ':' in #if expression: " + s};
        int64_t b = ternary();
        return c ? a : b;
    }
};

class Preprocessor {
public:
    Preprocessor(const ShaderIncludeResolver &r) : resolve(r) {}
    std::unordered_map<std::string, Macro> defines;
    std::vector<std::string> extensions;
    std::string out;

    void run(const std::string &source) {
        pushFront(stripComments(source));
        bool blank = true;
        while (!in.empty()) {
            if (++steps > 4000000) throw Fail{"preprocessing budget exceeded (recursive macro?)"};
            std::string line = std::move(in.front());
            in.pop_front();
            size_t h = line.find_first_not_of(" \t");
            if (h != std::string::npos && line[h] == '#' && !(h + 1 < line.size() && line[h + 1] == '#')) {
                directive(line, h);
                continue;
            }
            if (!active()) continue;
            if (!text(line)) continue;
            line = pasteRemaining(line);
            bool empty = line.find_first_not_of(" \t") == std::string::npos;
            if (empty && blank) continue;
            blank = empty;
            out += line;
            out += '\n';
        }
        if (!conds.empty()) throw Fail{"unterminated #if"};
    }

private:
    struct Cond { bool parent, taken, on; };
    const ShaderIncludeResolver &resolve;
    std::deque<std::string> in;
    std::vector<Cond> conds;
    std::map<std::pair<std::string, size_t>, Macro> blocks;
    std::unordered_set<std::string> blockNames, once;
    uint64_t steps = 0;
    int includes = 0;

    bool active() const { return conds.empty() || conds.back().on; }
    void pushFront(const std::string &textBlock) {
        auto lines = splitLines(textBlock);
        in.insert(in.begin(), lines.begin(), lines.end());
    }
    // Appends the next non-directive input line; false when none is available.
    bool joinNext(std::string &line) {
        if (in.empty()) return false;
        size_t h = in.front().find_first_not_of(" \t");
        if (h != std::string::npos && in.front()[h] == '#') return false;
        line += ' ';
        line += in.front();
        in.pop_front();
        return true;
    }

    // Finds the first #macro invocation and replaces it with its body.
    bool spliceBlock(std::string &line) {
        if (blockNames.empty()) return false;
        for (size_t i = 0; i < line.size();) {
            if (numberStart(line, i)) { i = numberEnd(line, i); continue; }
            if (!identStart(line[i])) { ++i; continue; }
            size_t j = i;
            while (j < line.size() && identChar(line[j])) ++j;
            std::string id = line.substr(i, j - i);
            size_t k = j;
            while (k < line.size() && space(line[k])) ++k;
            if (k < line.size() && line[k] == '(' && blockNames.count(id)) {
                std::vector<std::string> args;
                size_t close = 0;
                if (!parseArgs(line, k, args, close)) throw NeedMore{};
                auto it = blocks.find({id, args.size()});
                if (it != blocks.end()) {
                    std::string body = substitute(it->second, args, args);
                    bool multi = body.find('\n') != std::string::npos || body.find('#') != std::string::npos;
                    line = line.substr(0, i) + (multi ? "\n" + body + "\n" : trim(body)) + line.substr(close + 1);
                    return true;
                }
            }
            i = j;
        }
        return false;
    }

    // Expands #define macros in place. Hidden names prevent self-recursion.
    std::string expand(std::string s, const std::vector<std::string> &hidden, bool expression) {
        struct Region { std::string name; size_t tail; };
        std::vector<Region> regions;
        for (size_t i = 0; i < s.size();) {
            while (!regions.empty() && i >= s.size() - regions.back().tail) regions.pop_back();
            if (numberStart(s, i)) { i = numberEnd(s, i); continue; }
            if (!identStart(s[i])) { ++i; continue; }
            size_t j = i;
            while (j < s.size() && identChar(s[j])) ++j;
            std::string id = s.substr(i, j - i);
            auto it = defines.find(id);
            bool blocked = it == defines.end();
            for (size_t r = 0; !blocked && r < regions.size(); ++r) blocked = regions[r].name == id;
            for (size_t r = 0; !blocked && r < hidden.size(); ++r) blocked = hidden[r] == id;
            if (blocked) { i = j; continue; }
            const Macro &m = it->second;
            std::string replacement;
            size_t end = j;
            if (m.function) {
                size_t k = j;
                while (k < s.size() && space(s[k])) ++k;
                if (k >= s.size()) {
                    if (hidden.empty() && regions.empty() && !expression) throw NeedMore{};
                    i = j;
                    continue;
                }
                if (s[k] != '(') { i = j; continue; }
                std::vector<std::string> raw;
                size_t close = 0;
                if (!parseArgs(s, k, raw, close)) {
                    if (hidden.empty() && !expression) throw NeedMore{};
                    i = j;
                    continue;
                }
                if (raw.size() != m.params.size()) {
                    if (m.params.size() == 1 && raw.empty()) raw.push_back("");
                    else { i = j; continue; }
                }
                std::vector<std::string> names = hidden, expanded;
                for (auto &r : regions) names.push_back(r.name);
                for (auto &a : raw) expanded.push_back(expand(a, names, expression));
                replacement = substitute(m, raw, expanded);
                end = close + 1;
            } else {
                replacement = expression && trim(m.body).empty() ? "1" : m.body;
            }
            if (++steps > 4000000) throw Fail{"macro expansion budget exceeded at " + id};
            size_t tail = s.size() - end;
            s = s.substr(0, i) + replacement + s.substr(end);
            regions.push_back({id, tail});
        }
        return s;
    }

    // Returns true when the (rewritten) line should be emitted.
    bool text(std::string &line) {
        for (int guard = 0; guard < 4096; ++guard) {
            try {
                if (spliceBlock(line)) {
                    if (line.find('\n') != std::string::npos) { pushFront(line); return false; }
                    continue;
                }
                std::string expanded = expand(line, {}, false);
                if (expanded != line) {
                    std::string probe = expanded;
                    if (spliceBlock(probe)) {
                        if (probe.find('\n') != std::string::npos) { pushFront(probe); return false; }
                        line = probe;
                        continue;
                    }
                }
                line = expanded;
                return true;
            } catch (const NeedMore &) {
                if (!joinNext(line)) {
                    // Nothing more to read: emit the line without the dangling invocation.
                    std::string copy = line;
                    try { line = expand(copy, {"\x01"}, false); } catch (const NeedMore &) { line = copy; }
                    return true;
                }
            }
        }
        throw Fail{"macro expansion did not settle: " + line.substr(0, 120)};
    }

    bool condition(std::string expr) {
        // Resolve defined X / defined(X) before macro expansion.
        std::string resolved;
        for (size_t i = 0; i < expr.size();) {
            if (numberStart(expr, i)) { size_t j = numberEnd(expr, i); resolved += expr.substr(i, j - i); i = j; continue; }
            if (!identStart(expr[i])) { resolved += expr[i++]; continue; }
            size_t j = i;
            while (j < expr.size() && identChar(expr[j])) ++j;
            std::string id = expr.substr(i, j - i);
            if (id != "defined") { resolved += id; i = j; continue; }
            while (j < expr.size() && space(expr[j])) ++j;
            bool paren = j < expr.size() && expr[j] == '(';
            if (paren) { ++j; while (j < expr.size() && space(expr[j])) ++j; }
            size_t k = j;
            while (k < expr.size() && identChar(expr[k])) ++k;
            if (k == j) throw Fail{"malformed defined() in: " + expr};
            resolved += defines.count(expr.substr(j, k - j)) ? "1" : "0";
            if (paren) { while (k < expr.size() && space(expr[k])) ++k; if (k < expr.size() && expr[k] == ')') ++k; }
            i = k;
        }
        std::string expanded = pasteRemaining(expand(resolved, {}, true));
        return Evaluator(expanded).run() != 0;
    }

    void directive(const std::string &line, size_t hash) {
        size_t a = hash + 1;
        while (a < line.size() && space(line[a])) ++a;
        size_t b = a;
        while (b < line.size() && identChar(line[b])) ++b;
        const std::string name = line.substr(a, b - a);
        const std::string rest = trim(line.substr(b));

        if (name == "if" || name == "ifdef" || name == "ifndef") {
            bool parent = active(), on = false;
            if (parent) {
                if (name == "if") on = condition(rest);
                else {
                    std::string id = pasteRemaining(rest);
                    size_t e = 0;
                    while (e < id.size() && identChar(id[e])) ++e;
                    on = (defines.count(id.substr(0, e)) != 0) == (name == "ifdef");
                }
            }
            conds.push_back({parent, on, on});
            return;
        }
        if (name == "elif" || name == "else") {
            if (conds.empty()) throw Fail{"#" + name + " without #if"};
            Cond &c = conds.back();
            bool on = c.parent && !c.taken && (name == "else" || condition(rest));
            c.on = on;
            c.taken = c.taken || on;
            return;
        }
        if (name == "endif") {
            if (conds.empty()) throw Fail{"#endif without #if"};
            conds.pop_back();
            return;
        }
        if (!active()) return;

        if (name == "define") {
            // Paste the name first so "NAME##Suffix(args) body" is handled.
            std::string full = pasteNameOnly(rest);
            size_t e = 0;
            while (e < full.size() && identChar(full[e])) ++e;
            if (e == 0) throw Fail{"malformed #define: " + line};
            Macro m;
            std::string id = full.substr(0, e);
            if (e < full.size() && full[e] == '(') {
                size_t close = full.find(')', e);
                if (close == std::string::npos) throw Fail{"malformed #define: " + line};
                m.function = true;
                std::string params = full.substr(e + 1, close - e - 1);
                size_t p = 0;
                while (p <= params.size()) {
                    size_t q = params.find(',', p);
                    if (q == std::string::npos) q = params.size();
                    std::string param = trim(params.substr(p, q - p));
                    if (!param.empty()) m.params.push_back(param);
                    p = q + 1;
                }
                e = close + 1;
            }
            m.body = trim(full.substr(e));
            defines[id] = std::move(m);
            return;
        }
        if (name == "undef") {
            std::string id = pasteRemaining(rest);
            size_t e = 0;
            while (e < id.size() && identChar(id[e])) ++e;
            defines.erase(id.substr(0, e));
            return;
        }
        if (name == "include") {
            size_t s0 = rest.find_first_of("<\""), s1 = s0 == std::string::npos ? s0 : rest.find_first_of(">\"", s0 + 1);
            if (s1 == std::string::npos) throw Fail{"malformed #include: " + line};
            std::string file = rest.substr(s0 + 1, s1 - s0 - 1), body;
            if (once.count(file)) return;
            if (++includes > 256) throw Fail{"too many includes"};
            if (!resolve || !resolve(file, body)) throw Fail{"missing include " + file};
            body = stripComments(body);
            if (body.find("#pragma once") != std::string::npos) once.insert(file);
            pushFront(body);
            return;
        }
        if (name == "macro") {
            size_t open = rest.find('(');
            size_t close = open == std::string::npos ? open : rest.find(')', open);
            if (close == std::string::npos) throw Fail{"malformed #macro: " + line};
            Macro m;
            m.function = true;
            std::string id = trim(pasteRemaining(rest.substr(0, open)));
            std::string params = rest.substr(open + 1, close - open - 1);
            size_t p = 0;
            while (p <= params.size()) {
                size_t q = params.find(',', p);
                if (q == std::string::npos) q = params.size();
                std::string param = trim(params.substr(p, q - p));
                if (!param.empty()) m.params.push_back(param);
                p = q + 1;
            }
            int depth = 1;
            std::vector<std::string> body;
            while (depth > 0) {
                if (in.empty()) throw Fail{"unterminated #macro " + id};
                std::string l = std::move(in.front());
                in.pop_front();
                size_t h = l.find_first_not_of(" \t");
                if (h != std::string::npos && l[h] == '#') {
                    size_t n = h + 1;
                    while (n < l.size() && space(l[n])) ++n;
                    if (l.compare(n, 8, "endmacro") == 0) { if (--depth == 0) break; }
                    else if (l.compare(n, 5, "macro") == 0 && !(n + 5 < l.size() && identChar(l[n + 5]))) ++depth;
                }
                body.push_back(std::move(l));
            }
            while (!body.empty() && body.back().find_first_not_of(" \t") == std::string::npos) body.pop_back();
            size_t first = 0;
            while (first < body.size() && body[first].find_first_not_of(" \t") == std::string::npos) ++first;
            for (size_t i = first; i < body.size(); ++i) {
                if (i > first) m.body += '\n';
                m.body += body[i];
            }
            blockNames.insert(id);
            blocks[{id, m.params.size()}] = std::move(m);
            return;
        }
        if (name == "endmacro") throw Fail{"#endmacro without #macro"};
        if (name == "error") throw Fail{"#error " + rest};
        if (name == "extension") { extensions.push_back("#extension " + rest); return; }
        if (name == "version" || name == "line") return;
        if (name == "pragma") {
            if (rest.compare(0, 4, "once") != 0) { out += "#pragma " + rest + "\n"; }
            return;
        }
        throw Fail{"unknown directive: " + trim(line)};
    }

    // Applies "##" pasting to the macro-name part of a #define only, leaving
    // the body's own pastes for expansion time.
    static std::string pasteNameOnly(const std::string &rest) {
        size_t i = 0;
        std::string head;
        for (;;) {
            while (i < rest.size() && identChar(rest[i])) head += rest[i++];
            size_t j = i;
            while (j < rest.size() && space(rest[j])) ++j;
            if (j + 1 < rest.size() && rest[j] == '#' && rest[j + 1] == '#') {
                j += 2;
                while (j < rest.size() && space(rest[j])) ++j;
                i = j;
                continue;
            }
            break;
        }
        return head + rest.substr(i);
    }
};

} // namespace

ShaderPreprocessResult preprocessLensShader(const std::string &source, const ShaderDefines &defines,
                                            const ShaderIncludeResolver &resolve) {
    ShaderPreprocessResult result;
    Preprocessor pre(resolve);
    for (const auto &d : defines) {
        Macro m;
        m.body = d.second;
        pre.defines[d.first] = m;
    }
    try {
        pre.run(source);
        result.ok = true;
        result.source = std::move(pre.out);
        result.extensions = std::move(pre.extensions);
    } catch (const Fail &f) {
        result.error = f.message;
    }
    return result;
}
