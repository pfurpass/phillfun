#include "chronos.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <chrono>
#include <cstring>
#include <map>
#include <random>
#include <sstream>

#include "crypto.hpp"

namespace aether::chronos {

// ---------------------------------------------------------------------------
// Bijektive Grundfunktionen
// ---------------------------------------------------------------------------
namespace {
uint64_t inv_shl_xor(uint64_t y, int s) {
    uint64_t x = y;
    for (int i = 0; i * s < 64; ++i) x = y ^ (x << s);
    return x;
}
uint64_t inv_shr_xor(uint64_t y, int s) {
    uint64_t x = y;
    for (int i = 0; i * s < 64; ++i) x = y ^ (x >> s);
    return x;
}
}  // namespace

uint64_t xorshift_fwd(uint64_t x) {
    x ^= x << 13;
    x ^= x >> 7;
    x ^= x << 17;
    return x;
}

uint64_t xorshift_inv(uint64_t x) {
    x = inv_shl_xor(x, 17);
    x = inv_shr_xor(x, 7);
    x = inv_shl_xor(x, 13);
    return x;
}

uint64_t mul_inverse(uint64_t a) {
    uint64_t inv = a;  // korrekt auf 3 Bit für ungerade a
    for (int i = 0; i < 5; ++i) inv *= 2 - a * inv;  // Newton: 3 -> 6 -> 12 -> 24 -> 48 -> 96 Bit
    return inv;
}

// Nicht-invertierbare Rundenfunktion – die Feistel-Struktur macht den Gesamtschritt trotzdem bijektiv.
uint64_t feistel_f(uint64_t x, uint64_t k) {
    uint64_t z = x ^ k;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return std::rotl(z, 17) + k;
}

std::string_view op_name(Op op) {
    switch (op) {
        case Op::NOP: return "NOP";
        case Op::HALT: return "HALT";
        case Op::ADD: return "ADD";
        case Op::SUB: return "SUB";
        case Op::XOR: return "XOR";
        case Op::SWAP: return "SWAP";
        case Op::ADDI: return "ADDI";
        case Op::SUBI: return "SUBI";
        case Op::XORI: return "XORI";
        case Op::MULI: return "MULI";
        case Op::ROL: return "ROL";
        case Op::ROR: return "ROR";
        case Op::ROLR: return "ROLR";
        case Op::RORR: return "RORR";
        case Op::NOT: return "NOT";
        case Op::NEG: return "NEG";
        case Op::MEM_XOR: return "MEM_XOR";
        case Op::MEM_ADD: return "MEM_ADD";
        case Op::MEM_SUB: return "MEM_SUB";
        case Op::MEM_SWAP: return "MEM_SWAP";
        case Op::FEISTEL: return "FEISTEL";
        case Op::ENTROPY_INJECT: return "ENTROPY_INJECT";
        case Op::LBL_PAIR: return "LBL_PAIR";
        case Op::JNE_PAIR: return "JNE_PAIR";
    }
    return "?";
}

// ---------------------------------------------------------------------------
// Assembler
// ---------------------------------------------------------------------------
namespace {

// Operandenformen
enum class Fmt { None, RR_Distinct, GG_Distinct, GI, GI_Odd, GImm6, G, VV, GA_Distinct, GRR_Feistel, RR, RRL };

struct OpSpec {
    Op op;
    Fmt fmt;
};

const std::map<std::string, OpSpec>& op_table() {
    static const std::map<std::string, OpSpec> t = {
        {"NOP", {Op::NOP, Fmt::None}},
        {"HALT", {Op::HALT, Fmt::None}},
        {"ADD", {Op::ADD, Fmt::RR_Distinct}},
        {"SUB", {Op::SUB, Fmt::RR_Distinct}},
        {"XOR", {Op::XOR, Fmt::RR_Distinct}},
        {"SWAP", {Op::SWAP, Fmt::GG_Distinct}},
        {"ADDI", {Op::ADDI, Fmt::GI}},
        {"SUBI", {Op::SUBI, Fmt::GI}},
        {"XORI", {Op::XORI, Fmt::GI}},
        {"MULI", {Op::MULI, Fmt::GI_Odd}},
        {"ROL", {Op::ROL, Fmt::GImm6}},
        {"ROR", {Op::ROR, Fmt::GImm6}},
        {"ROLR", {Op::ROLR, Fmt::RR_Distinct}},
        {"RORR", {Op::RORR, Fmt::RR_Distinct}},
        {"NOT", {Op::NOT, Fmt::G}},
        {"NEG", {Op::NEG, Fmt::G}},
        {"MEM_XOR", {Op::MEM_XOR, Fmt::VV}},
        {"MEM_ADD", {Op::MEM_ADD, Fmt::VV}},
        {"MEM_SUB", {Op::MEM_SUB, Fmt::VV}},
        {"MEM_SWAP", {Op::MEM_SWAP, Fmt::GA_Distinct}},
        {"FEISTEL", {Op::FEISTEL, Fmt::GRR_Feistel}},
        {"ENTROPY_INJECT", {Op::ENTROPY_INJECT, Fmt::G}},
        {"LBL_PAIR", {Op::LBL_PAIR, Fmt::RR}},
        {"JNE_PAIR", {Op::JNE_PAIR, Fmt::RRL}},
    };
    return t;
}

std::string upper(std::string_view s) {
    std::string o(s);
    for (auto& c : o) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return o;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}

bool is_ident(std::string_view s) {
    if (s.empty() || !(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_')) return false;
    return std::all_of(s.begin(), s.end(), [](char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; });
}

// Entfernt Kommentare (';' oder '#'), respektiert Zeichenketten in Anführungszeichen
std::string_view strip_comment(std::string_view line) {
    bool in_str = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (in_str) {
            if (c == '\\') ++i;
            else if (c == '"') in_str = false;
        } else if (c == '"') {
            in_str = true;
        } else if (c == ';' || c == '#') {
            return line.substr(0, i);
        }
    }
    return line;
}

bool parse_reg(std::string_view tok, int& r) {
    const std::string u = upper(trim(tok));
    if (u == "RS" || u == "R_SILICON") {
        r = kRs;
        return true;
    }
    if (u.size() < 2 || u.size() > 3 || u[0] != 'R') return false;
    int v = 0;
    for (size_t i = 1; i < u.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(u[i]))) return false;
        v = v * 10 + (u[i] - '0');
    }
    if (u.size() == 3 && u[1] == '0') return false;
    if (v >= kNumGpr) return false;
    r = v;
    return true;
}

bool parse_imm(std::string_view tok, uint64_t& out) {
    std::string_view s = trim(tok);
    if (!s.empty() && s[0] == '#') s.remove_prefix(1);
    bool neg = false;
    if (!s.empty() && (s[0] == '-' || s[0] == '+')) {
        neg = s[0] == '-';
        s.remove_prefix(1);
    }
    if (s.empty()) return false;
    int base = 10;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        s.remove_prefix(2);
    } else if (s.size() > 2 && s[0] == '0' && (s[1] == 'b' || s[1] == 'B')) {
        base = 2;
        s.remove_prefix(2);
    }
    if (s.empty()) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c == '_') continue;
        int d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else return false;
        if (d >= base) return false;
        const auto ub = static_cast<uint64_t>(base);
        const auto ud = static_cast<uint64_t>(d);
        if (v > (~uint64_t{0} - ud) / ub) return false;  // Überlauf
        v = v * ub + ud;
    }
    out = v;
    if (neg) out = 0 - out;
    return true;
}

std::vector<std::string_view> split_commas(std::string_view s) {
    std::vector<std::string_view> parts;
    if (trim(s).empty()) return parts;
    size_t start = 0;
    for (size_t i = 0; i <= s.size(); ++i) {
        if (i == s.size() || s[i] == ',') {
            parts.push_back(trim(s.substr(start, i - start)));
            start = i + 1;
        }
    }
    return parts;
}

bool parse_string_literal(std::string_view s, std::vector<uint8_t>& out, std::string& err) {
    s = trim(s);
    if (s.size() < 2 || s.front() != '"' || s.back() != '"') {
        err = "Zeichenkette in Anführungszeichen erwartet";
        return false;
    }
    s = s.substr(1, s.size() - 2);
    for (size_t i = 0; i < s.size(); ++i) {
        char c = s[i];
        if (c != '\\') {
            out.push_back(static_cast<uint8_t>(c));
            continue;
        }
        if (++i >= s.size()) {
            err = "unvollständige Escape-Sequenz";
            return false;
        }
        switch (s[i]) {
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case '0': out.push_back(0); break;
            case '\\': out.push_back('\\'); break;
            case '"': out.push_back('"'); break;
            case 'x': {
                uint64_t v;
                if (i + 2 >= s.size()) {  // s[i+1] und s[i+2] müssen existieren
                    err = "\\x braucht zwei Hex-Ziffern";
                    return false;
                }
                if (!parse_imm(std::string("0x") + std::string(s.substr(i + 1, 2)), v)) {
                    err = "\\x braucht zwei Hex-Ziffern";
                    return false;
                }
                out.push_back(static_cast<uint8_t>(v));
                i += 2;
                break;
            }
            default: err = "unbekannte Escape-Sequenz"; return false;
        }
    }
    return true;
}

}  // namespace

AsmResult assemble(std::string_view source) {
    AsmResult res;
    if (source.size() > 128 * 1024) {
        res.error = "Quelltext zu groß (max. 128 KB)";
        return res;
    }
    auto fail = [&](int line, std::string msg) {
        res.ok = false;
        res.error = "Zeile " + std::to_string(line) + ": " + msg;
        res.error_line = line;
        return res;
    };

    std::map<std::string, uint32_t> labels;
    std::map<std::string, int> label_lines;
    std::vector<std::string> pending_labels;
    struct Fixup {
        uint32_t idx;
        std::string label;
        int line;
    };
    std::vector<Fixup> fixups;
    Program& prog = res.program;
    int line_no = 0;
    size_t pos = 0;

    while (pos <= source.size()) {
        size_t nl = source.find('\n', pos);
        if (nl == std::string_view::npos) nl = source.size();
        std::string_view raw = source.substr(pos, nl - pos);
        pos = nl + 1;
        ++line_no;
        std::string_view line = trim(strip_comment(raw));

        // Labels "name:" am Zeilenanfang (mehrere erlaubt)
        while (true) {
            const size_t colon = line.find(':');
            if (colon == std::string_view::npos) break;
            const std::string_view cand = trim(line.substr(0, colon));
            if (!is_ident(cand) || op_table().count(upper(cand))) break;
            const std::string key = upper(cand);
            if (labels.count(key) || std::find(pending_labels.begin(), pending_labels.end(), key) != pending_labels.end())
                return fail(line_no, "Label '" + std::string(cand) + "' doppelt definiert");
            pending_labels.push_back(key);
            label_lines[key] = line_no;
            line = trim(line.substr(colon + 1));
        }
        if (line.empty()) {
            if (pos > source.size()) break;
            continue;
        }

        // Mnemonic / Direktive abtrennen
        size_t sp = 0;
        while (sp < line.size() && !std::isspace(static_cast<unsigned char>(line[sp]))) ++sp;
        const std::string mnem = upper(line.substr(0, sp));
        const std::string_view rest = trim(line.substr(sp));

        if (mnem[0] == '.') {
            // Direktiven: .ascii ADDR "text" | .hex ADDR HEX | .u64 ADDR WERT
            size_t sp2 = 0;
            while (sp2 < rest.size() && !std::isspace(static_cast<unsigned char>(rest[sp2]))) ++sp2;
            uint64_t addr;
            if (!parse_imm(rest.substr(0, sp2), addr)) return fail(line_no, "Adresse erwartet");
            const std::string_view arg = trim(rest.substr(sp2));
            std::vector<uint8_t> bytes;
            if (mnem == ".ASCII") {
                std::string err;
                if (!parse_string_literal(arg, bytes, err)) return fail(line_no, err);
            } else if (mnem == ".HEX") {
                std::string hex;
                for (char c : arg)
                    if (!std::isspace(static_cast<unsigned char>(c))) hex.push_back(c);
                if (hex.size() % 2) return fail(line_no, ".hex braucht eine gerade Anzahl Hex-Ziffern");
                for (size_t i = 0; i < hex.size(); i += 2) {
                    uint64_t v;
                    if (!parse_imm("0x" + hex.substr(i, 2), v)) return fail(line_no, "ungültige Hex-Ziffern");
                    bytes.push_back(static_cast<uint8_t>(v));
                }
            } else if (mnem == ".U64") {
                uint64_t v;
                if (!parse_imm(arg, v)) return fail(line_no, "Zahl erwartet");
                for (int i = 0; i < 8; ++i) bytes.push_back(static_cast<uint8_t>(v >> (8 * i)));
            } else {
                return fail(line_no, "unbekannte Direktive " + mnem + " (erlaubt: .ascii, .hex, .u64)");
            }
            if (addr >= kMemSize || addr + bytes.size() > kMemSize)
                return fail(line_no, "Daten liegen außerhalb der 64 KB");
            prog.data.emplace_back(static_cast<uint16_t>(addr), std::move(bytes));
            if (pos > source.size()) break;
            continue;
        }

        auto it = op_table().find(mnem);
        if (it == op_table().end()) return fail(line_no, "unbekannter Befehl '" + std::string(line.substr(0, sp)) + "'");
        if (prog.code.size() >= kMaxProgram) return fail(line_no, "Programm zu lang (max. 8192 Befehle)");

        Instr in;
        in.op = it->second.op;
        in.line = line_no;
        const auto ops = split_commas(rest);
        auto need = [&](size_t n) { return ops.size() == n; };
        auto reg = [&](size_t i, int& r, bool allow_rs) -> bool {
            if (!parse_reg(ops[i], r)) return false;
            return allow_rs || r != kRs;
        };
        int ra = 0, rb = 0, rc = 0;
        uint64_t imm = 0;
        const std::string name = std::string(op_name(in.op));

        switch (it->second.fmt) {
            case Fmt::None:
                if (!need(0)) return fail(line_no, name + " hat keine Operanden");
                break;
            case Fmt::RR_Distinct:
                if (!need(2) || !reg(0, ra, false) || !reg(1, rb, true))
                    return fail(line_no, name + " Rd, Rs erwartet (Rd = R0–R15, Rs auch RS)");
                if (ra == rb) return fail(line_no, name + " mit identischen Registern wäre nicht umkehrbar");
                break;
            case Fmt::GG_Distinct:
                if (!need(2) || !reg(0, ra, false) || !reg(1, rb, false)) return fail(line_no, name + " Ra, Rb erwartet");
                if (ra == rb) return fail(line_no, name + " mit identischen Registern ist sinnlos");
                break;
            case Fmt::GI:
            case Fmt::GI_Odd:
            case Fmt::GImm6:
                if (!need(2) || !reg(0, ra, false) || !parse_imm(ops[1], imm))
                    return fail(line_no, name + " Rd, Konstante erwartet");
                if (it->second.fmt == Fmt::GI_Odd && (imm & 1) == 0)
                    return fail(line_no, "MULI braucht eine ungerade Konstante (nur dann ist x·k mod 2⁶⁴ bijektiv)");
                if (it->second.fmt == Fmt::GImm6) imm &= 63;
                break;
            case Fmt::G:
                if (!need(1) || !reg(0, ra, false)) return fail(line_no, name + " Rd erwartet (R0–R15)");
                break;
            case Fmt::VV:
                if (!need(2) || !reg(0, ra, true) || !reg(1, rb, true))
                    return fail(line_no, name + " Rwert, Radresse erwartet");
                break;
            case Fmt::GA_Distinct:
                if (!need(2) || !reg(0, ra, false) || !reg(1, rb, true))
                    return fail(line_no, name + " Rd, Radresse erwartet");
                if (ra == rb) return fail(line_no, "MEM_SWAP: Ziel- und Adressregister müssen verschieden sein");
                break;
            case Fmt::GRR_Feistel:
                if (!need(3) || !reg(0, ra, false) || !reg(1, rb, true) || !reg(2, rc, true))
                    return fail(line_no, "FEISTEL Rd, Rx, Rk erwartet");
                if (ra == rb || ra == rc) return fail(line_no, "FEISTEL: Rd darf nicht Eingang der Rundenfunktion sein");
                break;
            case Fmt::RR:
                if (!need(2) || !reg(0, ra, true) || !reg(1, rb, true)) return fail(line_no, name + " Ra, Rb erwartet");
                break;
            case Fmt::RRL: {
                if (!need(3) || !reg(0, ra, true) || !reg(1, rb, true) || !is_ident(ops[2]))
                    return fail(line_no, "JNE_PAIR Ra, Rb, label erwartet");
                fixups.push_back({static_cast<uint32_t>(prog.code.size()), upper(ops[2]), line_no});
                break;
            }
        }
        in.a = static_cast<uint8_t>(ra);
        in.b = static_cast<uint8_t>(rb);
        in.c = static_cast<uint8_t>(rc);
        in.imm = imm;
        if (in.op == Op::MULI) in.imm_inv = mul_inverse(imm);
        for (auto& l : pending_labels) labels[l] = static_cast<uint32_t>(prog.code.size());
        pending_labels.clear();
        prog.code.push_back(in);
        if (pos > source.size()) break;
    }

    if (!pending_labels.empty()) {
        // Label am Ende zeigt auf das automatisch angehängte HALT
        for (auto& l : pending_labels) labels[l] = static_cast<uint32_t>(prog.code.size());
    }
    if (prog.code.empty() || prog.code.back().op != Op::HALT) {
        Instr h;
        h.op = Op::HALT;
        h.line = line_no;
        prog.code.push_back(h);
    }

    // Sprungpaare auflösen: jedes JNE_PAIR zeigt auf genau ein LBL_PAIR und umgekehrt
    std::vector<int> lbl_refs(prog.code.size(), 0);
    for (const auto& f : fixups) {
        auto it = labels.find(f.label);
        if (it == labels.end()) return fail(f.line, "Label '" + f.label + "' nicht gefunden");
        const uint32_t target = it->second;
        if (prog.code[target].op != Op::LBL_PAIR)
            return fail(f.line, "Sprungziel '" + f.label + "' muss ein LBL_PAIR sein (sonst ist der Rückweg unbestimmt)");
        if (++lbl_refs[target] > 1)
            return fail(f.line, "LBL_PAIR '" + f.label + "' hat bereits einen JNE_PAIR-Partner (nur Paare erlaubt)");
        prog.code[f.idx].partner = target;
        prog.code[target].partner = f.idx;
    }
    for (size_t i = 0; i < prog.code.size(); ++i) {
        if (prog.code[i].op == Op::LBL_PAIR && lbl_refs[i] == 0)
            return fail(prog.code[i].line, "LBL_PAIR ohne zugehöriges JNE_PAIR (braucht Label + genau einen Sprung)");
    }
    res.ok = true;
    return res;
}

// ---------------------------------------------------------------------------
// VM
// ---------------------------------------------------------------------------
void VM::load(const Program& p, uint64_t silicon_seed) {
    code_ = p.code;
    r_.fill(0);
    std::fill(mem_.begin(), mem_.end(), 0);
    for (const auto& [addr, bytes] : p.data) std::memcpy(mem_.data() + addr, bytes.data(), bytes.size());
    seed_ = silicon_seed ? silicon_seed : 0x9E3779B97F4A7C15ull;  // 0 ist Fixpunkt von xorshift
    r_[kRs] = seed_;
    pc_ = 0;
    cycle_ = 0;
    fault_.clear();
}

uint64_t VM::load64(uint64_t addr) const {
    uint64_t v;
    std::memcpy(&v, mem_.data() + (addr & (kMemSize - 8)), 8);
    return v;
}

void VM::store64(uint64_t addr, uint64_t v) { std::memcpy(mem_.data() + (addr & (kMemSize - 8)), &v, 8); }

void VM::apply(const Instr& in) {
    uint64_t& A = r_[in.a];
    const uint64_t B = r_[in.b];
    switch (in.op) {
        case Op::ADD: A += B; break;
        case Op::SUB: A -= B; break;
        case Op::XOR: A ^= B; break;
        case Op::SWAP: std::swap(r_[in.a], r_[in.b]); break;
        case Op::ADDI: A += in.imm; break;
        case Op::SUBI: A -= in.imm; break;
        case Op::XORI: A ^= in.imm; break;
        case Op::MULI: A *= in.imm; break;
        case Op::ROL: A = std::rotl(A, static_cast<int>(in.imm)); break;
        case Op::ROR: A = std::rotr(A, static_cast<int>(in.imm)); break;
        case Op::ROLR: A = std::rotl(A, static_cast<int>(B & 63)); break;
        case Op::RORR: A = std::rotr(A, static_cast<int>(B & 63)); break;
        case Op::NOT: A = ~A; break;
        case Op::NEG: A = 0 - A; break;
        case Op::MEM_XOR: store64(B, load64(B) ^ r_[in.a]); break;
        case Op::MEM_ADD: store64(B, load64(B) + r_[in.a]); break;
        case Op::MEM_SUB: store64(B, load64(B) - r_[in.a]); break;
        case Op::MEM_SWAP: {
            const uint64_t m = load64(B);
            store64(B, A);
            A = m;
            break;
        }
        case Op::FEISTEL: A ^= feistel_f(r_[in.b], r_[in.c]); break;
        case Op::ENTROPY_INJECT:
            A ^= r_[kRs];
            r_[kRs] = xorshift_fwd(r_[kRs]);
            break;
        case Op::NOP:
        case Op::HALT:
        case Op::LBL_PAIR:
        case Op::JNE_PAIR: break;
    }
}

void VM::unapply(const Instr& in) {
    uint64_t& A = r_[in.a];
    const uint64_t B = r_[in.b];
    switch (in.op) {
        case Op::ADD: A -= B; break;
        case Op::SUB: A += B; break;
        case Op::XOR: A ^= B; break;
        case Op::SWAP: std::swap(r_[in.a], r_[in.b]); break;
        case Op::ADDI: A -= in.imm; break;
        case Op::SUBI: A += in.imm; break;
        case Op::XORI: A ^= in.imm; break;
        case Op::MULI: A *= in.imm_inv; break;
        case Op::ROL: A = std::rotr(A, static_cast<int>(in.imm)); break;
        case Op::ROR: A = std::rotl(A, static_cast<int>(in.imm)); break;
        case Op::ROLR: A = std::rotr(A, static_cast<int>(B & 63)); break;
        case Op::RORR: A = std::rotl(A, static_cast<int>(B & 63)); break;
        case Op::NOT: A = ~A; break;
        case Op::NEG: A = 0 - A; break;
        case Op::MEM_XOR: store64(B, load64(B) ^ r_[in.a]); break;
        case Op::MEM_ADD: store64(B, load64(B) - r_[in.a]); break;
        case Op::MEM_SUB: store64(B, load64(B) + r_[in.a]); break;
        case Op::MEM_SWAP: {
            const uint64_t m = load64(B);
            store64(B, A);
            A = m;
            break;
        }
        case Op::FEISTEL: A ^= feistel_f(r_[in.b], r_[in.c]); break;
        case Op::ENTROPY_INJECT:
            r_[kRs] = xorshift_inv(r_[kRs]);
            A ^= r_[kRs];
            break;
        case Op::NOP:
        case Op::HALT:
        case Op::LBL_PAIR:
        case Op::JNE_PAIR: break;
    }
}

bool VM::forward1() {
    if (code_.empty() || !fault_.empty()) return false;
    const Instr& in = code_[pc_];
    if (in.op == Op::HALT) return false;
    uint32_t next = pc_ + 1;
    bool jumped = false;
    if (in.op == Op::JNE_PAIR) {
        if (cond(in)) {
            next = in.partner;
            jumped = true;
        }
    } else {
        apply(in);
    }
    // Umkehrbarkeits-Wächter: An einem LBL_PAIR muss dessen Bedingung eindeutig verraten,
    // ob wir per Sprung (Bedingung wahr) oder per Durchlauf (falsch) angekommen sind.
    const Instr& n = code_[next];
    if (n.op == Op::LBL_PAIR) {
        const bool c = cond(n);
        if (jumped && !c) {
            fault_ = "Umkehrbarkeit verletzt (Zeile " + std::to_string(n.line) +
                     "): Sprung zu LBL_PAIR, dessen Bedingung falsch ist – Rückweg wäre mehrdeutig";
            return false;
        }
        if (!jumped && c) {
            unapply(in);
            fault_ = "Umkehrbarkeit verletzt (Zeile " + std::to_string(n.line) +
                     "): Durchlauf in LBL_PAIR, obwohl dessen Bedingung wahr ist – Rückweg wäre mehrdeutig";
            return false;
        }
    }
    pc_ = next;
    ++cycle_;
    return true;
}

bool VM::backward1() {
    if (code_.empty() || !fault_.empty() || cycle_ == 0) return false;
    const Instr& cur = code_[pc_];
    uint32_t p;
    if (cur.op == Op::LBL_PAIR && cond(cur)) {
        p = cur.partner;  // wir kamen über den Sprung
        if (!cond(code_[p])) {
            fault_ = "Inkonsistenter Zustand: Sprungbedingung am Partner ist falsch";
            return false;
        }
    } else {
        if (pc_ == 0) {
            fault_ = "Inkonsistenter Zustand: kein Vorgänger von PC 0";
            return false;
        }
        p = pc_ - 1;
        const Instr& prev = code_[p];
        if (prev.op == Op::HALT || (prev.op == Op::JNE_PAIR && cond(prev))) {
            fault_ = "Inkonsistenter Zustand: Vorgänger hätte nicht durchlaufen werden können";
            return false;
        }
    }
    unapply(code_[p]);
    pc_ = p;
    --cycle_;
    return true;
}

int64_t VM::step(int64_t n) {
    int64_t done = 0;
    if (n > 0) {
        while (done < n && forward1()) ++done;
    } else {
        while (done > n && backward1()) --done;
    }
    return done;
}

std::array<uint8_t, 32> VM::state_hash() const {
    std::vector<uint8_t> buf(sizeof(uint64_t) * r_.size() + 4 + 8 + mem_.size());
    size_t o = 0;
    std::memcpy(buf.data() + o, r_.data(), sizeof(uint64_t) * r_.size());
    o += sizeof(uint64_t) * r_.size();
    std::memcpy(buf.data() + o, &pc_, 4);
    o += 4;
    std::memcpy(buf.data() + o, &cycle_, 8);
    o += 8;
    std::memcpy(buf.data() + o, mem_.data(), mem_.size());
    return crypto::sha256(buf.data(), buf.size());
}

// ---------------------------------------------------------------------------
// Beispielprogramme
// ---------------------------------------------------------------------------
const std::vector<Example>& examples() {
    static const std::vector<Example> ex = {
        {"fib", "Fibonacci-Pendel",
         R"(; Fibonacci-Pendel – eine vollständig umkehrbare Fibonacci-Folge
; Jeder Schritt (a, b) -> (b, a+b) besteht nur aus ADD + SWAP.
; Die Glieder werden per MEM_XOR in den Speicher gespiegelt (Adresse R10).
; Tipp: bis zum HALT laufen lassen, dann mit -1 / Scrubber zurückspulen.
        XORI R2, 1            ; F(1) = 1 (alle Register starten bei 0)
        XORI R9, 90           ; 90 Glieder passen in 64 Bit
loop:   LBL_PAIR R12, R15     ; rückwärts: R12 != 0  =>  kam vom Sprung
        ADD R1, R2
        SWAP R1, R2           ; (a, b) -> (b, a+b)
        MEM_XOR R2, R10       ; F(n) nach mem[R10]
        ADDI R10, 8
        ADDI R12, 1
        JNE_PAIR R12, R9, loop
        HALT
)"},
        {"feistel", "Feistel-Chiffre (16 Runden)",
         R"(; Reversible Feistel-Chiffre: 16 Runden über 2 Blöcke à 16 Byte.
; Es gibt KEINE Entschlüsselungsroutine – zurückspulen IST entschlüsseln.
.ascii 0x0000 "AETHER-CORE: Zeit ist umkehrbar!"
        XORI R13, 0x0123456789ABCDEF   ; Rundenschlüssel-Basis K
        XORI R14, 0x0F1E2D3C4B5A6978   ; Whitening-Schlüssel
        XORI R9, 2                     ; Anzahl Blöcke
        XORI R8, 16                    ; Runden
block:  LBL_PAIR R12, R15
        MEM_SWAP R1, R10               ; L laden (Speicherzelle wird 0)
        ADDI R10, 8
        MEM_SWAP R2, R10               ; R laden
round:  LBL_PAIR R11, R15
        XOR R13, R11                   ; Rundenschlüssel K ^ i
        FEISTEL R1, R2, R13            ; L ^= F(R, K ^ i)
        XOR R13, R11                   ; K wiederherstellen
        SWAP R1, R2
        ADDI R11, 1
        JNE_PAIR R11, R8, round
        SUB R11, R8                    ; Zähler reversibel auf 0 (R8 ist konstant)
        XOR R1, R14
        MEM_SWAP R2, R10               ; R zurückschreiben
        SUBI R10, 8
        MEM_SWAP R1, R10               ; L zurückschreiben
        ADDI R10, 16
        ADDI R12, 1
        JNE_PAIR R12, R9, block
        HALT
)"},
        {"mixer", "Silicon-Chaos-Mixer",
         R"(; Silicon-Chaos-Mixer: R_SILICON (RS) streut Entropie über den Speicher.
; ENTROPY_INJECT: Rd ^= RS, danach entwickelt sich RS per bijektivem xorshift weiter –
; deshalb kann auch dieser chaotische Lauf bitgenau zurückgespult werden.
        XORI R9, 8192          ; Iterationen
        XORI R5, 0x9E3779B97F4A7C15
loop:   LBL_PAIR R12, R15
        ENTROPY_INJECT R1
        MULI R1, 0xD6E8FEB86659FD93
        ROL R1, 23
        ADD R2, R1
        ROLR R2, R1
        MEM_XOR R2, R1         ; mem[R1] ^= R2
        ADD R3, RS
        XOR R4, R3
        MEM_ADD R4, R2         ; mem[R2] += R4
        ADD R10, R5
        MEM_XOR R3, R10        ; mem[R10] ^= R3
        ADDI R12, 1
        JNE_PAIR R12, R9, loop
        HALT
)"},
    };
    return ex;
}

std::string selftest_source() {
    return R"(; Selbsttest – nutzt jeden Befehl des Befehlssatzes
        XORI R9, 1000000
        XORI R8, 7
outer:  LBL_PAIR R12, R15
        ENTROPY_INJECT R1
        MULI R1, 0xD6E8FEB86659FD93
        ROL R1, 23
        ROR R2, 5
        ADD R2, R1
        SUB R3, R2
        ROLR R3, R1
        RORR R4, R2
        NOT R4
        NEG R5
        XOR R4, R3
        XORI R6, 0x5A5A
        FEISTEL R6, R1, R4
        SWAP R6, R7
        MEM_XOR R2, R1
        MEM_ADD R3, R4
        MEM_SUB R1, R2
        MEM_SWAP R5, R3
        SUBI R6, 3
        ADDI R7, 11
        ADD R7, RS
        NOP
inner:  LBL_PAIR R11, R15
        XOR R13, R11
        FEISTEL R13, R12, R2
        ADDI R11, 1
        JNE_PAIR R11, R8, inner
        SUB R11, R8
        ADDI R12, 1
        JNE_PAIR R12, R9, outer
        HALT
)";
}

std::string fusion_source(const std::vector<uint8_t>& text, uint64_t target_cycles, int& blocks, int& rounds) {
    blocks = std::max<int>(1, static_cast<int>((text.size() + 15) / 16));
    const int64_t per_block = (static_cast<int64_t>(target_cycles) - 4) / blocks;
    rounds = static_cast<int>(std::max<int64_t>(1, (per_block - 13) / 7));
    std::vector<uint8_t> padded(text);
    padded.resize(static_cast<size_t>(blocks) * 16, 0);
    std::ostringstream o;
    o << "; AETHER-CORE Fusion: Silicon-Seeded Reversible Execution\n"
      << "; Klartext (" << text.size() << " Byte) liegt ab 0x0000, " << blocks << " Block(e) à 16 Byte.\n"
      << "; Schlüssel: R13/R14 entstehen per ENTROPY_INJECT aus R_SILICON (live aus dem Harvester).\n"
      << "; " << rounds << " Feistel-Runden pro Block  ≈ " << (4 + blocks * (13 + 7 * rounds)) << " Takte.\n"
      << ".hex 0x0000 " << crypto::hex(padded.data(), padded.size()) << "\n"
      << "        ENTROPY_INJECT R13     ; Schlüssel-Hälfte 1 <- R_SILICON\n"
      << "        ENTROPY_INJECT R14     ; Schlüssel-Hälfte 2 <- R_SILICON\n"
      << "        XORI R9, " << blocks << "\n"
      << "        XORI R8, " << rounds << "\n"
      << "block:  LBL_PAIR R12, R15\n"
      << "        MEM_SWAP R1, R10       ; L laden\n"
      << "        ADDI R10, 8\n"
      << "        MEM_SWAP R2, R10       ; R laden\n"
      << "        ENTROPY_INJECT R13     ; Blockschlüssel weiterdrehen (RS entwickelt sich bijektiv)\n"
      << "round:  LBL_PAIR R11, R15\n"
      << "        XOR R13, R11\n"
      << "        FEISTEL R1, R2, R13    ; L ^= F(R, K ^ i)\n"
      << "        XOR R13, R11\n"
      << "        SWAP R1, R2\n"
      << "        ADDI R11, 1\n"
      << "        JNE_PAIR R11, R8, round\n"
      << "        SUB R11, R8\n"
      << "        XOR R1, R14            ; Whitening\n"
      << "        MEM_SWAP R2, R10\n"
      << "        SUBI R10, 8\n"
      << "        MEM_SWAP R1, R10\n"
      << "        ADDI R10, 16\n"
      << "        ADDI R12, 1\n"
      << "        JNE_PAIR R12, R9, block\n"
      << "        HALT\n";
    return o.str();
}

// ---------------------------------------------------------------------------
// Selbsttest
// ---------------------------------------------------------------------------
SelfTestResult run_selftest(uint64_t silicon_seed, uint64_t cycles) {
    SelfTestResult r;
    const auto t0 = std::chrono::steady_clock::now();
    auto done = [&](bool ok, std::string msg) {
        r.ok = ok;
        r.message = std::move(msg);
        r.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        return r;
    };

    // 1) Bijektive Primitive
    std::mt19937_64 rng(silicon_seed);
    for (int i = 0; i < 10000; ++i) {
        const uint64_t x = rng();
        if (xorshift_inv(xorshift_fwd(x)) != x) return done(false, "xorshift-Umkehrung fehlerhaft");
        const uint64_t odd = rng() | 1;
        if (odd * mul_inverse(odd) != 1) return done(false, "modulare Inverse fehlerhaft");
    }

    // 2) 100.000 Takte vorwärts + 100.000 rückwärts, SHA-256-Vergleich
    auto as = assemble(selftest_source());
    if (!as.ok) return done(false, "Selbsttest-Programm: " + as.error);
    VM vm;
    vm.load(as.program, silicon_seed);
    const auto h0 = vm.state_hash();
    const int64_t f = vm.step(static_cast<int64_t>(cycles));
    if (f != static_cast<int64_t>(cycles)) return done(false, "Vorwärtslauf stoppte früh: " + vm.fault());
    const auto h1 = vm.state_hash();
    const int64_t b = vm.step(-static_cast<int64_t>(cycles));
    const auto h2 = vm.state_hash();
    r.cycles = cycles;
    r.hash_start = crypto::hex(h0.data(), h0.size());
    r.hash_mid = crypto::hex(h1.data(), h1.size());
    r.hash_end = crypto::hex(h2.data(), h2.size());
    if (b != -static_cast<int64_t>(cycles)) return done(false, "Rückwärtslauf stoppte früh: " + vm.fault());
    if (h0 == h1) return done(false, "Zustand hat sich vorwärts nicht verändert");
    if (h0 != h2) return done(false, "Zustand nach Rückspulen weicht ab!");

    // 3) Alle Beispielprogramme bis HALT und zurück
    for (const auto& ex : examples()) {
        auto ea = assemble(ex.source);
        if (!ea.ok) return done(false, "Beispiel '" + ex.title + "': " + ea.error);
        VM v;
        v.load(ea.program, silicon_seed ^ 0xABCDEF);
        const auto s0 = v.state_hash();
        const int64_t n = v.step(5'000'000);
        if (!v.halted()) return done(false, "Beispiel '" + ex.title + "' erreicht HALT nicht: " + v.fault());
        v.step(-n);
        if (v.state_hash() != s0) return done(false, "Beispiel '" + ex.title + "' nicht umkehrbar");
    }
    return done(true, "100.000 Takte vorwärts + rückwärts bitgenau, alle Beispiele umkehrbar");
}

}  // namespace aether::chronos
