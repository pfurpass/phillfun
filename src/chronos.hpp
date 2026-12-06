// AETHER-CORE – Subsystem B: Chronos-VM
//
// Register-VM mit vollständig bijektivem Befehlssatz. Es gibt KEINEN Verlauf, keine
// Snapshots und kein Undo-Log: Ein Rückwärtsschritt bestimmt den Vorgänger-Befehl allein
// aus dem aktuellen Zustand (über symmetrische Sprungpaare JNE_PAIR/LBL_PAIR) und wendet
// dessen mathematische Umkehrung an.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aether::chronos {

constexpr int kNumGpr = 16;
constexpr int kRs = 16;  // Index von R_SILICON
constexpr size_t kMemSize = 64 * 1024;
constexpr size_t kMaxProgram = 8192;

enum class Op : uint8_t {
    NOP,
    HALT,
    ADD,
    SUB,
    XOR,
    SWAP,
    ADDI,
    SUBI,
    XORI,
    MULI,
    ROL,
    ROR,
    ROLR,
    RORR,
    NOT,
    NEG,
    MEM_XOR,
    MEM_ADD,
    MEM_SUB,
    MEM_SWAP,
    FEISTEL,
    ENTROPY_INJECT,
    LBL_PAIR,
    JNE_PAIR,
};

struct Instr {
    Op op = Op::NOP;
    uint8_t a = 0, b = 0, c = 0;
    uint64_t imm = 0;
    uint64_t imm_inv = 0;  // vorberechnete Umkehrung (z. B. modulare Inverse bei MULI)
    uint32_t partner = 0;  // JNE_PAIR -> Ziel-LBL, LBL_PAIR -> zugehöriger JNE
    int line = 0;          // Quelltextzeile (1-basiert)
};

struct Program {
    std::vector<Instr> code;
    std::vector<std::pair<uint16_t, std::vector<uint8_t>>> data;  // Speicher-Initialisierung
};

struct AsmResult {
    bool ok = false;
    std::string error;
    int error_line = 0;
    Program program;
};

AsmResult assemble(std::string_view source);
std::string_view op_name(Op op);

// Bijektive Hilfsfunktionen (öffentlich für den Selbsttest)
uint64_t xorshift_fwd(uint64_t x);
uint64_t xorshift_inv(uint64_t x);
uint64_t mul_inverse(uint64_t odd);
uint64_t feistel_f(uint64_t x, uint64_t k);

class VM {
public:
    void load(const Program& p, uint64_t silicon_seed);
    // Positiv = vorwärts, negativ = rückwärts. Gibt die tatsächlich ausgeführten Schritte zurück.
    int64_t step(int64_t n);
    bool forward1();
    bool backward1();

    std::array<uint8_t, 32> state_hash() const;

    const std::array<uint64_t, kNumGpr + 1>& regs() const { return r_; }
    const std::vector<uint8_t>& memory() const { return mem_; }
    uint32_t pc() const { return pc_; }
    uint64_t cycle() const { return cycle_; }
    bool halted() const { return !code_.empty() && code_[pc_].op == Op::HALT; }
    const std::string& fault() const { return fault_; }
    int current_line() const { return code_.empty() ? 0 : code_[pc_].line; }
    uint64_t silicon_seed() const { return seed_; }
    bool loaded() const { return !code_.empty(); }

private:
    uint64_t load64(uint64_t addr) const;
    void store64(uint64_t addr, uint64_t v);
    void apply(const Instr& in);
    void unapply(const Instr& in);
    bool cond(const Instr& in) const { return r_[in.a] != r_[in.b]; }

    std::array<uint64_t, kNumGpr + 1> r_{};
    std::vector<uint8_t> mem_ = std::vector<uint8_t>(kMemSize, 0);
    std::vector<Instr> code_;
    uint32_t pc_ = 0;
    uint64_t cycle_ = 0;  // reiner Zähler, kein Verlauf
    uint64_t seed_ = 0;
    std::string fault_;
};

// Beispielprogramme und Fusion-Generator
struct Example {
    std::string id;
    std::string title;
    std::string source;
};
const std::vector<Example>& examples();
std::string selftest_source();
// Erzeugt das Fusion-Programm (Silicon-geseedete Feistel-Chiffre über den Text, ~target Takte)
std::string fusion_source(const std::vector<uint8_t>& text, uint64_t target_cycles, int& blocks, int& rounds);

struct SelfTestResult {
    bool ok = false;
    uint64_t cycles = 0;
    std::string hash_start, hash_mid, hash_end;
    double ms = 0;
    std::string message;
};
SelfTestResult run_selftest(uint64_t silicon_seed, uint64_t cycles = 100000);

}  // namespace aether::chronos
