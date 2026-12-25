// Check 4: the disassembly difference followed as a dataflow; the material constants a stage reads
// Part of shadow_inst.h, included there in its place (inside its namespace); not a header of its own.

// ---------------------------------------------------------------------------
// Check 4 (R12 sec. 1.3): disassembly diff of (a) and (b), as a dataflow
// compare. fxc reschedules independent instructions and renames temps when
// the two instructions are added (seen on model_vs: the input moves are
// emitted after the loads in (b)), so a line diff cannot pass. Instead:
//  - declarations: (b) = (a) + dcl_input_sgv v<iid>.x, instance_id +
//    dcl_resource_structured t127, 4 (dcl_temps may differ);
//  - opcodes: multiset (b) = (a) + one iadd + one ld_structured_indexable;
//  - dataflow: both programs are evaluated symbolically per component (value
//    numbering; temps are only names). (a)'s posStructOffset read
//    cb<slot>[reg].<comp> and (b)'s qvInstOffsets[qvPsoBase + SV_InstanceID]
//    stand for the same symbol. Every output component must end with the same
//    value: the same operations with the same modifiers on the same inputs, in
//    the same order along every dependency chain. Control flow, indexable
//    temps and unknown operand forms are rejected (not seen in model_vs or
//    lk_shadow_vs).
// ---------------------------------------------------------------------------

struct DisasmDiff {
  uint32_t instrA = 0, instrB = 0;  // instructions, without ret
  uint32_t outputs = 0;             // output components compared
  std::string extra;                // (b)-only opcodes
};

namespace dfa {

struct Operand {
  std::string text;    // as written, without modifiers and swizzle
  char kind = 0;       // 'r' temp, 'v' input, 'o' output, 'c' cb, 'l' literal, 't' resource, 's' sampler, 'n' null
  int index = -1;      // register number (cb: slot)
  int cbReg = -1;      // static cb register
  std::string cbName;  // "cb<N>" or "icb"
  std::string dynReg;  // dynamic cb index register ("r3"), its component and offset
  int dynComp = 0, dynOff = 0;
  int sw[4] = {0, 1, 2, 3};
  int swn = 0;  // swizzle/mask letters (0 = none)
  std::vector<std::string> lit;
  bool neg = false, abs = false;
};

inline std::string Trim(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) ++a;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) --b;
  return s.substr(a, b - a);
}

inline int CompOf(char c) { return c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : c == 'w' ? 3 : -1; }

// Splits at commas outside () and [].
inline std::vector<std::string> SplitOperands(const std::string& s) {
  std::vector<std::string> out;
  int depth = 0;
  std::string cur;
  for (char c : s) {
    if (c == '(' || c == '[') ++depth;
    if (c == ')' || c == ']') --depth;
    if (c == ',' && depth == 0) {
      out.push_back(Trim(cur));
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!Trim(cur).empty()) out.push_back(Trim(cur));
  return out;
}

inline bool ParseOperand(std::string s, Operand& o) {
  s = Trim(s);
  if (!s.empty() && s[0] == '-') {
    o.neg = true;
    s = Trim(s.substr(1));
  }
  if (s.size() >= 2 && s[0] == '|') {
    const size_t e = s.find('|', 1);
    if (e == std::string::npos) return false;
    o.abs = true;
    s = s.substr(1, e - 1) + s.substr(e + 1);
  }
  if (s == "null") {
    o.kind = 'n';
    return true;
  }
  if (s.compare(0, 2, "l(") == 0) {
    const size_t e = s.rfind(')');
    if (e == std::string::npos) return false;
    o.kind = 'l';
    o.text = s;
    for (const std::string& x : SplitOperands(s.substr(2, e - 2))) o.lit.push_back(x);
    return !o.lit.empty() && o.lit.size() <= 4;
  }
  // Swizzle / mask after the last '.' that is not inside [] or a number.
  std::string base = s, sw;
  const size_t dot = s.rfind('.');
  const size_t br = s.rfind(']');
  if (dot != std::string::npos && (br == std::string::npos || dot > br)) {
    base = s.substr(0, dot);
    sw = s.substr(dot + 1);
  }
  if (sw.size() > 4) return false;
  for (size_t i = 0; i < sw.size(); ++i) {
    const int c = CompOf(sw[i]);
    if (c < 0) return false;
    o.sw[i] = c;
  }
  o.swn = static_cast<int>(sw.size());
  o.text = base;
  const bool icb = base.compare(0, 4, "icb[") == 0;
  if (base.compare(0, 2, "cb") == 0 || icb) {
    o.kind = 'c';
    const size_t lb = base.find('[');
    const size_t rb = base.rfind(']');
    if (lb == std::string::npos || rb == std::string::npos || rb < lb) return false;
    o.index = icb ? -1 : atoi(base.c_str() + 2);  // icb: the immediate constant buffer (declared, compared)
    o.cbName = base.substr(0, lb);
    const std::string idx = Trim(base.substr(lb + 1, rb - lb - 1));
    if (!idx.empty() && idx[0] >= '0' && idx[0] <= '9') {
      o.cbReg = atoi(idx.c_str());
      return true;
    }
    // r<N>.<c> [+ K]
    const size_t d = idx.find('.');
    if (idx.empty() || idx[0] != 'r' || d == std::string::npos || d + 1 >= idx.size()) return false;
    o.dynReg = idx.substr(0, d);
    o.dynComp = CompOf(idx[d + 1]);
    const size_t plus = idx.find('+');
    o.dynOff = plus == std::string::npos ? 0 : atoi(idx.c_str() + plus + 1);
    return o.dynComp >= 0;
  }
  const char k = base.empty() ? 0 : base[0];
  if ((k == 'r' || k == 'v' || k == 'o' || k == 't' || k == 's') && base.size() >= 2 && base[1] >= '0' &&
      base[1] <= '9' && base.find_first_not_of("0123456789", 1) == std::string::npos) {
    o.kind = k;
    o.index = atoi(base.c_str() + 1);
    return true;
  }
  return false;  // indexable temps, special registers: not handled
}

struct Program {
  std::vector<std::string> decls;
  struct Instr {
    std::string op;  // full opcode token (with _sat and resource modifiers)
    std::string name;  // opcode without modifiers, e.g. "ld_structured_indexable"
    std::vector<Operand> ops;
  };
  std::vector<Instr> code;
};

inline const char* Parse(const std::string& text, Program& p) {
  size_t at = 0;
  bool header = false;
  while (at < text.size()) {
    size_t nl = text.find('\n', at);
    if (nl == std::string::npos) nl = text.size();
    std::string line = Trim(text.substr(at, nl - at));
    at = nl + 1;
    if (line.empty() || line.compare(0, 2, "//") == 0) continue;
    if (!header) {
      header = true;  // "vs_5_0"
      continue;
    }
    if (line.compare(0, 4, "dcl_") == 0) {
      // dcl_immediateConstantBuffer { {..}, ... } spans lines: keep it as one.
      int braces = 0;
      for (char ch : line) braces += ch == '{' ? 1 : ch == '}' ? -1 : 0;
      while (braces > 0 && at < text.size()) {
        size_t e = text.find('\n', at);
        if (e == std::string::npos) e = text.size();
        const std::string more = Trim(text.substr(at, e - at));
        at = e + 1;
        for (char ch : more) braces += ch == '{' ? 1 : ch == '}' ? -1 : 0;
        line += ' ';
        line += more;
      }
      if (braces != 0) return "unterminated declaration";
      p.decls.push_back(line);
      continue;
    }
    if (line[0] == '[' || line[0] == '{') return "instruction prefix not handled";
    // Opcode: up to the first space outside parentheses.
    int depth = 0;
    size_t sp = std::string::npos;
    for (size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '(') ++depth;
      if (line[i] == ')') --depth;
      if (line[i] == ' ' && depth == 0) {
        sp = i;
        break;
      }
    }
    Program::Instr in;
    in.op = sp == std::string::npos ? line : line.substr(0, sp);
    in.name = in.op.substr(0, in.op.find('('));
    if (in.name.size() > 4 && in.name.compare(in.name.size() - 4, 4, "_sat") == 0)
      in.name.resize(in.name.size() - 4);
    if (sp != std::string::npos)
      for (const std::string& s : SplitOperands(line.substr(sp + 1))) {
        Operand o;
        if (!ParseOperand(s, o)) return "operand form not handled";
        in.ops.push_back(o);
      }
    p.code.push_back(std::move(in));
  }
  return header ? nullptr : "empty disassembly";
}

// Value numbering shared by both programs.
class Values {
 public:
  int Id(const std::string& s) {
    auto it = ids_.find(s);
    if (it != ids_.end()) return it->second;
    const int id = static_cast<int>(ids_.size());
    ids_.emplace(s, id);
    return id;
  }
  int Apply(const std::string& op, const std::vector<int>& args) {
    std::string k = op;
    k += '(';
    for (int a : args) {
      k += std::to_string(a);
      k += ',';
    }
    k += ')';
    return Id(k);
  }

  // Debug: the expression a value id stands for.
  std::string Name(int id) const {
    for (auto& kv : ids_)
      if (kv.second == id) return kv.first;
    return "?";
  }

 private:
  std::unordered_map<std::string, int> ids_;
};

struct Special {
  int cbSlot = -1, cbReg = -1, cbComp = -1;  // posStructOffset / qvPsoBase location
  bool instanced = false;                    // (b)
  int iidReg = -1;                           // (b): SV_InstanceID input register (.x)
};

// Evaluates one program; outputs: "o<N>.<c>" -> value.
inline const char* Evaluate(const Program& p, const Special& sp, Values& vals,
                            std::map<std::string, int>& outputs) {
  std::unordered_map<int, std::array<int, 4>> temps;
  const int undef = vals.Id("undef");
  const int pso = vals.Id("PSO");
  const int base = vals.Id("BASE"), iid = vals.Id("IID");
  const int iadd1 = vals.Apply("iadd", {iid, base}), iadd2 = vals.Apply("iadd", {base, iid});
  auto readComp = [&](const Operand& o, int pos, int& out) -> const char* {
    const int c = o.swn == 0 ? pos : o.swn == 1 ? o.sw[0] : o.sw[pos < o.swn ? pos : o.swn - 1];
    int v;
    switch (o.kind) {
      case 'r': {
        auto it = temps.find(o.index);
        v = it == temps.end() ? undef : it->second[c];
        break;
      }
      case 'v':
        v = sp.instanced && o.index == sp.iidReg && c == 0 ? iid
                                                           : vals.Id("v" + std::to_string(o.index) + "." + "xyzw"[c]);
        break;
      case 'c':
        if (o.cbReg >= 0) {
          if (o.index == sp.cbSlot && o.cbReg == sp.cbReg && c == sp.cbComp)
            v = sp.instanced ? base : pso;
          else
            v = vals.Id(o.text + "." + "xyzw"[c]);
        } else {
          auto it = temps.find(atoi(o.dynReg.c_str() + 1));
          const int idx = it == temps.end() ? undef : it->second[o.dynComp];
          v = vals.Id(o.cbName + "[" + std::to_string(idx) + "+" + std::to_string(o.dynOff) +
                      "]." + "xyzw"[c]);
        }
        break;
      case 'l':
        v = vals.Id("l:" + o.lit[o.lit.size() == 1 ? 0 : (pos < static_cast<int>(o.lit.size()) ? pos : 0)]);
        break;
      default:
        return "unexpected source operand";
    }
    if (o.abs) v = vals.Apply("abs", {v});
    if (o.neg) v = vals.Apply("neg", {v});
    out = v;
    return nullptr;
  };
  auto write = [&](const Operand& d, int c, int v) -> const char* {
    if (d.kind == 'n') return nullptr;
    if (d.kind == 'r') {
      auto it = temps.find(d.index);
      if (it == temps.end()) it = temps.emplace(d.index, std::array<int, 4>{undef, undef, undef, undef}).first;
      it->second[c] = v;
      return nullptr;
    }
    if (d.kind == 'o') {
      outputs["o" + std::to_string(d.index) + "." + "xyzw"[c]] = v;
      return nullptr;
    }
    return "unexpected destination operand";
  };
  auto mask = [](const Operand& d, int* out) {
    if (d.swn == 0) {
      for (int i = 0; i < 4; ++i) out[i] = i;
      return 4;
    }
    for (int i = 0; i < d.swn; ++i) out[i] = d.sw[i];
    return d.swn;
  };
  static const char* const kCw[] = {
      "mov", "movc", "add", "mul", "mad", "div", "min", "max", "lt", "ge", "eq", "ne", "iadd", "imad", "ineg",
      "imin", "imax", "ilt", "ige", "ieq", "ine", "ishl", "ishr", "ushr", "and", "or", "xor", "not", "ftou", "ftoi",
      "utof", "itof", "rsq", "sqrt", "rcp", "exp", "log", "frc", "round_ne", "round_ni", "round_pi", "round_z",
      "f16tof32", "f32tof16", "ubfe", "ibfe", "bfi", "bfrev", "countbits", "firstbit_hi", "firstbit_lo",
      "firstbit_shi", "umin", "umax", "ult", "uge", "umad"};
  static const char* const kComm2[] = {"add", "mul", "min", "max", "eq", "ne", "iadd", "and", "or", "xor",
                                       "ieq", "ine", "imin", "imax", "umin", "umax"};
  static const char* const kTwoDst[] = {"sincos", "udiv", "imul", "umul", "uaddc", "usubb", "swapc"};
  static const char* const kFlow[] = {"if_z", "if_nz", "else", "endif", "loop", "endloop", "break", "breakc_z",
                                      "breakc_nz", "continue", "continuec_z", "continuec_nz", "switch", "case",
                                      "default", "endswitch", "call", "callc_z", "callc_nz", "retc_z", "retc_nz",
                                      "label", "discard_z", "discard_nz"};
  auto in = [](const std::string& n, const char* const* list, size_t count) {
    for (size_t i = 0; i < count; ++i)
      if (n == list[i]) return true;
    return false;
  };
  for (size_t i = 0; i < p.code.size(); ++i) {
    const Program::Instr& ins = p.code[i];
    const std::string& n = ins.name;
    if (n == "ret") {
      if (i + 1 != p.code.size()) return "ret before the end";
      continue;
    }
    if (in(n, kFlow, sizeof(kFlow) / sizeof(*kFlow))) return "control flow not handled";
    if (ins.ops.empty()) return "instruction without operands";
    int comps[4];
    const char* err = nullptr;
    // An instruction reads all its sources before it writes: destination
    // components are collected here and written at the end (mul r0, r0.xxxx).
    struct Pending {
      size_t dst;
      int comp, value;
    };
    std::vector<Pending> pend;
    if (n == "dp2" || n == "dp3" || n == "dp4") {
      if (ins.ops.size() != 3) return "dp: operand count";
      const int len = n[2] - '0';
      std::vector<int> args;
      for (int s = 1; s <= 2 && !err; ++s)
        for (int k = 0; k < len && !err; ++k) {
          int v;
          err = readComp(ins.ops[s], k, v);
          args.push_back(v);
        }
      if (err) return err;
      // dot(a, b) == dot(b, a) bit for bit (same products, same sum order).
      if (std::lexicographical_compare(args.begin() + len, args.end(), args.begin(), args.begin() + len))
        std::rotate(args.begin(), args.begin() + len, args.end());
      const int v = vals.Apply(ins.op, args);
      const int m = mask(ins.ops[0], comps);
      for (int k = 0; k < m; ++k) pend.push_back({0, comps[k], v});
    } else if (n.compare(0, 13, "ld_structured") == 0) {
      if (ins.ops.size() != 4 || ins.ops[3].kind != 't') return "ld_structured: operand form";
      int addr, off;
      if ((err = readComp(ins.ops[1], 0, addr)) || (err = readComp(ins.ops[2], 0, off))) return err;
      const Operand& res = ins.ops[3];
      const int m = mask(ins.ops[0], comps);
      for (int k = 0; k < m && !err; ++k) {
        int v;
        if (sp.instanced && res.index == 127)
          v = (addr == iadd1 || addr == iadd2) && off == vals.Id("l:0") ? pso : vals.Id("t127 misuse");
        else
          v = vals.Apply(ins.op + " " + res.text + "." + "xyzw"[res.sw[comps[k]]], {addr, off});
        pend.push_back({0, comps[k], v});
      }
    } else if (in(n, kTwoDst, sizeof(kTwoDst) / sizeof(*kTwoDst))) {
      if (ins.ops.size() < 3) return "two-destination op: operand count";
      for (int d = 0; d < 2 && !err; ++d) {
        if (ins.ops[d].kind == 'n') continue;
        const int m = mask(ins.ops[d], comps);
        for (int k = 0; k < m && !err; ++k) {
          std::vector<int> args;
          for (size_t s = 2; s < ins.ops.size() && !err; ++s) {
            int v;
            err = readComp(ins.ops[s], comps[k], v);
            args.push_back(v);
          }
          if (!err) pend.push_back({static_cast<size_t>(d), comps[k], vals.Apply(ins.op + "#" + std::to_string(d), args)});
        }
      }
    } else {
      // Component-wise ops read each source at the destination component's
      // position; any other op (resource loads, samples, unknown) is taken to
      // depend on all four positions of every source (conservative).
      const bool cw = in(n, kCw, sizeof(kCw) / sizeof(*kCw));
      const int m = mask(ins.ops[0], comps);
      for (int k = 0; k < m && !err; ++k) {
        std::vector<int> args;
        for (size_t s = 1; s < ins.ops.size() && !err; ++s) {
          const Operand& o = ins.ops[s];
          if (o.kind == 't' || o.kind == 's') {
            args.push_back(vals.Id(o.text + "." + "xyzw"[o.sw[o.swn ? comps[k] : 0]]));
            continue;
          }
          if (cw) {
            int v;
            err = readComp(o, comps[k], v);
            args.push_back(v);
          } else {
            for (int pos = 0; pos < 4 && !err; ++pos) {
              int v;
              err = readComp(o, pos, v);
              args.push_back(v);
            }
          }
        }
        // Operand order of commutative ops is not significant (IEEE and
        // integer a op b == b op a exactly); fxc swaps them when it reschedules.
        if (cw && args.size() >= 2 && (in(n, kComm2, sizeof(kComm2) / sizeof(*kComm2)) && args.size() == 2 ||
                                       (n == "mad" || n == "imad" || n == "umad") && args.size() == 3) &&
            args[1] < args[0])
          std::swap(args[0], args[1]);
        if (!err) pend.push_back({0, comps[k], vals.Apply(ins.op + (cw ? "" : "@" + std::to_string(comps[k])), args)});
      }
    }
    for (size_t w = 0; w < pend.size() && !err; ++w) err = write(ins.ops[pend[w].dst], pend[w].comp, pend[w].value);
    if (err) return err;
  }
  return nullptr;
}

inline bool Disassemble(const Compiler& c, const FxBlob& b, std::string& out) {
  if (!c.disassemble) return false;
  ID3DBlob* t = nullptr;
  if (FAILED(c.disassemble(b.p, b.n, 0, nullptr, &t)) || !t) return false;
  out.assign(static_cast<const char*>(t->GetBufferPointer()), t->GetBufferSize());
  t->Release();
  while (!out.empty() && out.back() == '\0') out.pop_back();
  return true;
}

}  // namespace dfa

// Check 4 for one VS pair. d is CompareVariants' result for the same pair
// (cbOffset, iidRegister); cbSlot is def_uniforms' VS bind point in (a).
inline const char* CompareDisasm(const Compiler& c, const FxBlob& a, const FxBlob& b, const VariantDiff& d,
                                 int cbSlot, DisasmDiff& out, std::string& detail) {
  std::string ta, tb;
  if (!dfa::Disassemble(c, a, ta) || !dfa::Disassemble(c, b, tb)) return "disassembly: D3DDisassemble failed";
  dfa::Program pa, pb;
  if (const char* w = dfa::Parse(ta, pa)) return detail = "(a)", w;
  if (const char* w = dfa::Parse(tb, pb)) return detail = "(b)", w;
  // Declarations.
  std::map<std::string, int> decl;
  for (const std::string& s : pa.decls)
    if (s.compare(0, 9, "dcl_temps") != 0) ++decl[s];
  for (const std::string& s : pb.decls)
    if (s.compare(0, 9, "dcl_temps") != 0) --decl[s];
  const std::string sgv = "dcl_input_sgv v" + std::to_string(d.iidRegister) + ".x, instance_id";
  const std::string t127 = "dcl_resource_structured t127, 4";
  for (auto& kv : decl) {
    const int want = kv.first == sgv || kv.first == t127 ? -1 : 0;
    if (kv.second != want) return detail = kv.first, "disassembly: declarations differ beyond the two additions";
  }
  if (decl.count(sgv) == 0 || decl.count(t127) == 0) return "disassembly: an expected declaration is missing in (b)";
  // Opcode multiset.
  std::map<std::string, int> ops;
  for (const auto& i : pa.code) ++ops[i.name];
  for (const auto& i : pb.code) --ops[i.name];
  for (auto& kv : ops) {
    const int want = kv.first == "iadd" || kv.first == "ld_structured_indexable" ? -1 : 0;
    if (kv.second != want) return detail = kv.first, "disassembly: opcodes differ beyond one iadd + one ld_structured";
  }
  out.extra = "iadd ld_structured_indexable";
  out.instrA = static_cast<uint32_t>(pa.code.size()) - (!pa.code.empty() && pa.code.back().name == "ret");
  out.instrB = static_cast<uint32_t>(pb.code.size()) - (!pb.code.empty() && pb.code.back().name == "ret");
  // Dataflow.
  dfa::Values vals;
  dfa::Special sa, sb;
  sa.cbSlot = sb.cbSlot = cbSlot;
  sa.cbReg = sb.cbReg = static_cast<int>(d.cbOffset / 16);
  sa.cbComp = sb.cbComp = static_cast<int>(d.cbOffset % 16 / 4);
  sb.instanced = true;
  sb.iidReg = static_cast<int>(d.iidRegister);
  std::map<std::string, int> oa, ob;
  if (const char* w = dfa::Evaluate(pa, sa, vals, oa)) return detail = "(a)", w;
  if (const char* w = dfa::Evaluate(pb, sb, vals, ob)) return detail = "(b)", w;
  if (oa.size() != ob.size()) return "disassembly: (b) writes other output components";
  for (auto& kv : oa) {
    auto it = ob.find(kv.first);
    if (it == ob.end() || it->second != kv.second) return detail = kv.first, "disassembly: dataflow differs";
  }
  out.outputs = static_cast<uint32_t>(oa.size());
  return nullptr;
}

// ---------------------------------------------------------------------------
// R13 stage-1 gate: which def_uniforms members each stage of a technique pass
// reads, from D3DReflect of our unmodified (a) compile (D3D_SVF_USED).
// prevFrameTransform = CB +0x20..+0x5f = mat+0xb0..0xef (the per-item matrix
// that 0x15e20 copies from item+0x60..0x9c). posStructOffset must be read by
// the VS only: in an instanced draw the leader's CB holds the group base.
// ---------------------------------------------------------------------------

constexpr const char* kMaterialCb = "def_uniforms";
constexpr uint32_t kMaterialCbSize = 0x130, kPrevOffset = 0x20, kPrevSize = 0x40, kPsoOffset = 0xfc;
constexpr int kStages = 6;  // PS VS GS HS DS CS (D3D10_SB program type)
constexpr const char* kStageName[kStages] = {"PS", "VS", "GS", "HS", "DS", "CS"};

struct PassGate {
  bool ok = false;          // every stage analysed
  bool prevUnused = false;  // prevFrameTransform unused in every stage
  bool psoVsOnly = false;   // posStructOffset read by the VS and by no other stage
  uint64_t used[2] = {};    // def_uniforms dwords read by any stage (bit i = bytes 4i..4i+3)
  uint32_t stages = 0;      // bit per program type present
  uint32_t psTargets = 0;   // SV_Target outputs of the pass's PS (G-buffer stage 2: the deferred PS writes 5-6)
  std::vector<std::string> names[kStages];  // used def_uniforms members per stage
  std::string why;
  // R14 lead 3 (G1) counter, from (a) independently of the CB gate above:
  // every resource the RDEF chunk of any stage of this pass binds (sorted,
  // unique), as TechniqueReads for one pass. readsOk false: readsWhy says why.
  bool readsOk = false;
  std::vector<std::string> reads;
  std::string readsWhy;
};

inline void MarkDwords(uint64_t m[2], uint32_t off, uint32_t size) {
  for (uint32_t dw = off / 4; dw < (off + size + 3) / 4 && dw < 128; ++dw) m[dw / 64] |= 1ull << (dw % 64);
}

// One shader blob: def_uniforms members it reads.
inline const char* ReflectMaterialCb(const Compiler& c, const FxBlob& b, int& stage, std::vector<std::string>& names,
                                     uint64_t used[2], bool& prev, bool& pso, uint32_t* targets = nullptr) {
  stage = DxbcProgramType(b.p, b.n);
  if (stage < 0 || stage >= kStages) return "unknown shader stage";
  ID3D11ShaderReflection* r = nullptr;
  if (FAILED(c.reflect(b.p, b.n, __uuidof(ID3D11ShaderReflection), reinterpret_cast<void**>(&r))) || !r)
    return "D3DReflect failed";
  const char* why = nullptr;
  D3D11_SHADER_DESC sd = {};
  r->GetDesc(&sd);
  if (targets && stage == 0) {
    *targets = 0;
    for (UINT i = 0; i < sd.OutputParameters; ++i) {
      D3D11_SIGNATURE_PARAMETER_DESC pd = {};
      if (SUCCEEDED(r->GetOutputParameterDesc(i, &pd)) && pd.SystemValueType == D3D_NAME_TARGET) ++*targets;
    }
  }
  for (UINT i = 0; !why && i < sd.ConstantBuffers; ++i) {
    ID3D11ShaderReflectionConstantBuffer* cb = r->GetConstantBufferByIndex(i);
    D3D11_SHADER_BUFFER_DESC bd = {};
    cb->GetDesc(&bd);
    if (bd.Type != D3D_CT_CBUFFER || strcmp(bd.Name, kMaterialCb) != 0) continue;
    if (bd.Size != kMaterialCbSize) {
      why = "def_uniforms has another size";
      break;
    }
    bool layoutPrev = false, layoutPso = false;
    for (UINT v = 0; v < bd.Variables; ++v) {
      D3D11_SHADER_VARIABLE_DESC vd = {};
      cb->GetVariableByIndex(v)->GetDesc(&vd);
      const bool isPrev = strcmp(vd.Name, "prevFrameTransform") == 0;
      const bool isPso = strcmp(vd.Name, "posStructOffset") == 0;
      layoutPrev |= isPrev && vd.StartOffset == kPrevOffset && vd.Size == kPrevSize;
      layoutPso |= isPso && vd.StartOffset == kPsoOffset && vd.Size == 4;
      if (!(vd.uFlags & D3D_SVF_USED)) continue;
      names.push_back(vd.Name);
      MarkDwords(used, vd.StartOffset, vd.Size);
      prev |= isPrev;
      pso |= isPso;
    }
    if (!layoutPrev || !layoutPso) why = "def_uniforms: prevFrameTransform or posStructOffset not at the analysed offset";
  }
  r->Release();
  return why;
}

inline void GatePass(const Compiler& c, const FxPass& pass, PassGate& g) {
  bool prev = false, psoOther = false, psoVs = false;
  for (const FxAssign& a : pass.assigns) {
    if (a.dynamic) {
      g.why = "a shader of the pass is selected at run time";
      return;
    }
    if (!a.shader.p) continue;
    int stage = -1;
    std::vector<std::string> names;
    bool p = false, s = false;
    uint32_t targets = 0;
    if (const char* w = ReflectMaterialCb(c, a.shader, stage, names, g.used, p, s, &targets)) {
      g.why = w;
      return;
    }
    g.stages |= 1u << stage;
    if (stage == 0) g.psTargets = targets;
    for (std::string& n : names) g.names[stage].push_back(std::move(n));
    prev |= p;
    (stage == 1 ? psoVs : psoOther) |= s;
  }
  if (!(g.stages & 2)) {
    g.why = "pass has no vertex shader";
    return;
  }
  g.ok = true;
  g.prevUnused = !prev;
  g.psoVsOnly = psoVs && !psoOther;
}

// The pass's read set for the G1 counter (PassGate::reads): the RDEF binding
// names of every shader the pass selects, any stage. Same rejections as
// TechniqueReads: a shader selected at run time, an assignment naming no
// variable, a blob without a program or a readable resource list.
inline void PassReads(const FxPass& pass, PassGate& g) {
  g.readsOk = false;
  g.reads.clear();
  g.readsWhy.clear();
  std::vector<std::string> reads;
  const char* names[shadowtex::kMaxBindings];
  for (const FxAssign& a : pass.assigns) {
    if (a.dynamic) {
      g.readsWhy = "a shader or state is selected at run time";
      return;
    }
    if (a.unresolved) {
      g.readsWhy = "an assignment names no variable of the effect";
      return;
    }
    if (!a.shader.p) continue;  // state assignment or NULL shader
    if (DxbcProgramType(a.shader.p, a.shader.n) < 0) {
      g.readsWhy = "a shader blob has no program";
      return;
    }
    const int n = shadowtex::ParseDxbcBindings(a.shader.p, a.shader.n, names, shadowtex::kMaxBindings);
    if (n < 0) {
      g.readsWhy = "a shader blob has no readable resource list";
      return;
    }
    for (int i = 0; i < n; ++i) reads.push_back(names[i]);
  }
  std::sort(reads.begin(), reads.end());
  reads.erase(std::unique(reads.begin(), reads.end()), reads.end());
  g.reads = std::move(reads);
  g.readsOk = true;
}
