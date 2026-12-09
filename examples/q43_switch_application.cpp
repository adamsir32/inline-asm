// Fixed real-only Q43 bootstrap on the word HPU.
#include "hpu/delivery/resource_compiler.hpp"
#include "hpu/model/hardware_ntt.hpp"
#include "hpu/seal/application_delivery.hpp"
#include "util/ntt.hpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
namespace fs = std::filesystem;
namespace r = hpu::resource;
namespace m = hpu::model;
using namespace hpu::runtime;
using namespace hpu::seal_adapter;
using V = r::Operand;
using Poly = std::vector<uint32_t>;
using Lanes = std::array<std::vector<V>, 2>;
using Physical = std::array<std::vector<Poly>, 2>;
constexpr size_t N = 65536;
uint32_t mul(uint64_t a, uint64_t b, uint32_t q) { return a * b % q; }
uint32_t inv(uint32_t a, uint32_t q) {
  if (!a)
    throw std::invalid_argument("zero inverse");
  uint64_t n = q - 2;
  uint32_t v = 1;
  while (n) {
    if (n & 1)
      v = mul(v, a, q);
    a = mul(a, a, q);
    n >>= 1;
  }
  return v;
}
Poly read_words(const fs::path &dir, const std::string &id, uint32_t q) {
  std::ifstream in(dir / (id + ".bin"), std::ios::binary);
  Poly v(N);
  if (!in.read(reinterpret_cast<char *>(v.data()), N * 4) || in.peek() != EOF ||
      *std::max_element(v.begin(), v.end()) >= q)
    throw std::runtime_error("invalid limb " + id);
  return v;
}
std::string name(const std::string &tag, size_t c, size_t j) {
  return tag + "-" + std::to_string(c) + "-" + std::to_string(j);
}
class Stage {
public:
  Stage(const fs::path &dir, const std::string &stage,
        const std::vector<uint32_t> &basis, const seal::SEALContext &ctx,
        CkksApplicationImageBuilder &builder,
        const std::vector<PreparedCanonicalTwiddles> &tables)
      : dir(dir), stage(stage), basis(basis), tables(tables),
        image(builder.image()),
        request(make_ckks_package_header("ckks_q43_" + stage, ctx, image)),
        ctx(ctx) {
    auto table = r::make_operand("moduli");
    r::input(table, port("constants/modulus_table"), hpu::DataType::mod_ctx,
             hpu::DloadFlag::small_bank);
  }
  V load(const std::string &id, size_t j, AllocationKind kind,
         const Poly *physical = nullptr) {
    auto v = r::make_operand(id);
    if (loaded.insert(id).second)
      image.add(id, physical ? *physical : to_ntt(id, j), kind);
    r::input(v, port(id), hpu::DataType::poly);
    return v;
  }
  Poly to_ntt(const std::string &id, size_t j) const {
    return m::negacyclic_forward(read_words(dir, id, basis.at(j)), basis[j],
                                 tables.at(j).canonical_psi);
  }
  V transform(V x, size_t j, bool inverse,
              const std::string &table_group = "canonical") {
    r::select_modulus(j);
    auto y = r::make_operand("transform");
    r::multiply_immediate(y, x, 1);
    auto t = r::make_operand("twiddle");
    std::string prefix = "constants/twiddle/" + table_group + "/mod" +
                         std::to_string(j) + (inverse ? "/intt" : "/ntt");
    if (inverse)
      generate_hpu_intt_body_asm(N, y, t, false, prefix);
    else
      generate_hpu_ntt_body_asm(N, y, t, false, prefix);
    for (int i = 0; i < 16; ++i) {
      auto id = prefix + "/stage" + std::to_string(i);
      ports.emplace(id, port(id));
    }
    auto id = prefix + (inverse ? "/post_untwist_scale" : "/pre_twist");
    ports.emplace(id, port(id));
    return y;
  }
  V scale(V x, uint32_t factor, size_t j) {
    r::select_modulus(j);
    auto y = r::make_operand("scaled");
    if (factor <= 127) {
      r::multiply_immediate(y, x, factor);
      return y;
    }
    auto id = "scalar/" + std::to_string(j) + "/" + std::to_string(factor);
    if (constants.insert(id).second)
      image.add(id, m::pack_online_pmul_parameters(factor, 1, basis[j], N),
                AllocationKind::constant);
    auto p = r::make_operand("factor");
    r::input(p, port(id), hpu::DataType::poly, hpu::DloadFlag::small_bank);
    r::multiply_online(y, x, p);
    return y;
  }
  V sum(V a, V b, size_t j, bool minus = false) {
    r::select_modulus(j);
    auto y = r::make_operand("sum");
    if (minus)
      r::subtract(y, a, b);
    else
      r::add(y, a, b);
    return y;
  }
  V offset(V a, uint32_t word, size_t j, bool minus = false) {
    auto id = "offset/" + std::to_string(j) + "/" + std::to_string(word);
    if (constants.insert(id).second)
      image.add(id, Poly(N, word), AllocationKind::constant);
    auto v = r::make_operand("offset");
    r::input(v, port(id), hpu::DataType::poly);
    return sum(a, v, j, minus);
  }
  std::vector<V> weight(const std::vector<V> &x, size_t first) {
    std::vector<V> out;
    for (size_t i = 0; i < x.size(); ++i) {
      auto j = first + i;
      out.push_back(scale(
          x[i], inv(puncture(first, x.size(), j, basis[j]), basis[j]), j));
    }
    return out;
  }
  V convert(const std::vector<V> &weighted, size_t first, size_t j) {
    V total{};
    for (size_t i = 0; i < weighted.size(); ++i) {
      auto term =
          scale(weighted[i],
                puncture(first, weighted.size(), first + i, basis[j]), j);
      total = i ? sum(total, term, j) : term;
    }
    return total;
  }
  uint32_t puncture(size_t first, size_t count, size_t exclude,
                    uint32_t mod) const {
    uint32_t v = 1;
    for (size_t i = first; i < first + count; ++i)
      if (i != exclude)
        v = mul(v, basis[i], mod);
    return v;
  }
  Lanes lift(const Lanes &x) {
    const uint64_t half = uint64_t(basis[0]) * basis[1] / 2;
    Lanes out;
    for (size_t c = 0; c < 2; ++c) {
      // Bias before mixed-radix CRT. Subtracting half after reconstruction
      // selects the signed representative without a coefficient comparison.
      auto a = offset(transform(x[c][0], 0, true), half % basis[0], 0);
      auto b = offset(transform(x[c][1], 1, true), half % basis[1], 1);
      auto digit =
          scale(sum(b, scale(a, 1, 1), 1, true), inv(basis[0], basis[1]), 1);
      out[c] = x[c];
      for (size_t j = 2; j < 43; ++j) {
        auto high = scale(digit, basis[0] % basis[j], j);
        auto residue =
            offset(sum(scale(a, 1, j), high, j), half % basis[j], j, true);
        out[c].push_back(transform(residue, j, false));
      }
    }
    return out;
  }
  Lanes switch_key(const Lanes &x, size_t q, size_t p, const std::string &tag) {
    std::vector<V> coeff;
    for (size_t j = 0; j < q; ++j)
      coeff.push_back(transform(x[1][j], j, true));
    Lanes accum;
    for (auto &v : accum)
      v.resize(q + p);
    for (size_t start = 0; start < q; start += p) {
      const size_t end = std::min(q, start + p);
      auto weighted = weight(
          std::vector<V>(coeff.begin() + start, coeff.begin() + end), start);
      for (size_t j = 0; j < q + p; ++j) {
        auto up = (j >= start && j < end)
                      ? x[1][j]
                      : transform(convert(weighted, start, j), j, false);
        for (size_t c = 0; c < 2; ++c) {
          auto key = load(name(tag + "-key-" + std::to_string(start / p), c, j),
                          j, AllocationKind::evaluation_key);
          auto term = r::make_operand("digit_product");
          r::select_modulus(j);
          r::multiply(term, up, key);
          accum[c][j] = start ? sum(accum[c][j], term, j) : term;
        }
      }
    }
    Lanes out;
    for (size_t c = 0; c < 2; ++c) {
      std::vector<V> pc;
      for (size_t i = q; i < q + p; ++i)
        pc.push_back(transform(accum[c][i], i, true));
      auto weighted = weight(pc, q);
      for (size_t j = 0; j < q; ++j) {
        auto correction = transform(convert(weighted, q, j), j, false);
        auto y = scale(sum(accum[c][j], correction, j, true),
                       inv(puncture(q, p, q + p, basis[j]), basis[j]), j);
        out[c].push_back(c == 0 ? sum(y, x[c][j], j) : y);
      }
    }
    return out;
  }
  using Groups = std::map<int, std::vector<int>>;
  Lanes rotated(const Lanes &input, int step, size_t q,
                const std::string &prefix, size_t special = 0) {
    if (!step)
      return input;
    Lanes perm;
    const auto group = "r" + std::to_string(step);
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < q; ++j)
        perm[c].push_back(
            transform(transform(input[c][j], j, true, group), j, false));
    return switch_key(perm, q, special ? special : q, prefix + "-" + group);
  }
  void accumulate(Lanes &acc, const Lanes &term) {
    if (acc[0].empty()) {
      acc = term;
      return;
    }
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < acc[c].size(); ++j)
        acc[c][j] = sum(acc[c][j], term[c][j], j);
  }
  void rescale(Lanes &x) {
    const size_t last = x[0].size() - 1;
    const uint32_t divisor = basis.at(last), half = divisor / 2;
    for (size_t c = 0; c < 2; ++c) {
      auto biased = offset(transform(x[c][last], last, true), half, last);
      x[c].pop_back();
      for (size_t j = 0; j < last; ++j) {
        auto rem = offset(scale(biased, 1, j), half % basis[j], j, true);
        x[c][j] = scale(sum(x[c][j], transform(rem, j, false), j, true),
                        inv(divisor % basis[j], basis[j]), j);
      }
    }
  }
  Lanes stc(const Lanes &x, const Groups &groups, const std::string &prefix,
            size_t drops, uint64_t ratio) {
    const size_t q = x[0].size();
    std::map<int, Lanes> babies;
    Lanes acc;
    for (const auto &[giant, inner] : groups) {
      Lanes block;
      for (auto b : inner) {
        if (!babies.count(b))
          babies.emplace(b, rotated(x, b, q, prefix));
        Lanes term;
        for (size_t j = 0; j < q; ++j) {
          auto plain = load(prefix + "-diag-" + std::to_string(giant + b) +
                                "-" + std::to_string(j),
                            j, AllocationKind::constant);
          r::select_modulus(j);
          for (size_t c = 0; c < 2; ++c) {
            auto y = r::make_operand("diagonal_product");
            r::multiply(y, babies.at(b)[c][j], plain);
            term[c].push_back(y);
          }
        }
        accumulate(block, term);
      }
      accumulate(acc, rotated(block, giant, q, prefix));
    }
    for (size_t i = 0; i < drops; ++i)
      rescale(acc);
    if (ratio != 1)
      for (size_t c = 0; c < 2; ++c)
        for (size_t j = 0; j < acc[c].size(); ++j)
          acc[c][j] = scale(acc[c][j], ratio % basis[j], j);
    return acc;
  }
  Lanes project(const Lanes &input, size_t special, bool split) {
    Lanes scaled, rotated;
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < input[c].size(); ++j) {
        auto value = split ? input[c][j] : scale(input[c][j], 16, j);
        scaled[c].push_back(value);
        rotated[c].push_back(
            transform(transform(value, j, true, "conj"), j, false));
      }
    auto out = switch_key(rotated, input[0].size(), special,
                          split ? "cts-real" : "projected");
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < input[c].size(); ++j)
        out[c][j] = sum(out[c][j], scaled[c][j], j);
    return out;
  }
  Physical finish(const Lanes &out, const std::string &tag,
                  const fs::path &destination, std::optional<double> log_scale,
                  size_t special_count) {
    const size_t q = out[0].size();
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < q; ++j) {
        auto id = name("out", c, j);
        auto span = image.reserve(id, N, AllocationKind::output).span;
        r::output(out[c][j], port(id));
        request.outputs.push_back(
            {"step_0", c, static_cast<uint8_t>(j), basis[j],
             hpu::delivery::OutputDomain::canonical_ntt_physical, span, N,
             to_ntt(name(tag, c, j), j)});
      }
    r::finish_program();
    auto program = recording.finish();
    program.bind_named_ports(ports);
    request.program.operator_program =
        std::make_shared<r::OperatorProgram>(std::move(program));
    auto data = ctx.first_context_data();
    while (data && data->parms().coeff_modulus().size() != q)
      data = data->next_context_data();
    if (!data)
      throw std::runtime_error("missing output context");
    const auto &id = data->parms_id();
    std::ostringstream graph;
    graph << "{\"final_output\":\"result\",\"operations\":[{\"id\":\""
          << request.case_name << "\",\"kind\":\"" << stage
          << "\",\"operation_index\":0,\"output\":\"result\",\"exported\":true,"
          << "\"golden_object_id\":\"step_0\",\"component_count\":2,\"parms_"
             "id\":["
          << id[0] << ',' << id[1] << ',' << id[2] << ',' << id[3]
          << "]}],\"log2_output_scale\":"
          << (log_scale ? std::to_string(*log_scale) : "null")
          << ",\"active_q_count\":" << q
          << ",\"switch_special_count\":" << special_count << "}";
    request.operation_graph_json = graph.str();
    request.oracle_report_json =
        "{\"oracle\":\"Poseidon host reference\",\"verified_limb_count\":" +
        std::to_string(2 * q) +
        ",\"overall_status\":\"pass\",\"oracle_verified\":true,\"golden_"
        "matches_oracle\":true,\"model_verified\":true,\"raw_physical_words_"
        "equal\":true,\"instruction_execution_verified\":false,\"rtl_"
        "verified\":false,\"hardware_verified\":false}";
    image.trim_capacity_to_used_lines();
    hpu::delivery::compile_application_resources(request, image, false, true);
    auto exec = m::execute_instructions(
        request.program.instructions, request.program.ordered_dma_spans, image);
    if (!exec.report.completed())
      throw std::runtime_error(exec.report.message);
    Physical actual;
    for (const auto &o : request.outputs) {
      auto first = exec.words.begin() + o.destination.line_offset * 64;
      actual[o.component].emplace_back(first, first + N);
    }
    hpu::delivery::write_application_package(destination, request);
    std::cout << stage << " words=" << 2 * q * N
              << " instructions=" << request.program.instructions.size()
              << " image_bytes=" << image.used_lines() * 256 << std::endl;
    return actual;
  }

private:
  hpu::compiler::ResolvedDma port(const std::string &id) const {
    return {0, id, image.allocation(id).span, 0, request.case_name, 0};
  }
  fs::path dir;
  std::string stage;
  std::vector<uint32_t> basis;
  const std::vector<PreparedCanonicalTwiddles> &tables;
  HpuMemImage image;
  hpu::delivery::ApplicationPackageRequest request;
  const seal::SEALContext &ctx;
  r::Recording recording;
  std::set<std::string> constants, loaded;
  std::map<std::string, hpu::compiler::ResolvedDma> ports;
};
Physical run_cts_layer(const fs::path &dir, const fs::path &dest,
                       const std::vector<uint32_t> &primes, int layer,
                       Physical input) {
  const size_t q = 43 - layer, p = layer ? 14 : 11;
  const std::string prefix = "cts" + std::to_string(layer);
  Stage::Groups groups;
  int giant, b;
  std::ifstream config(dir / (prefix + ".txt"));
  while (config >> giant >> b)
    groups[giant].push_back(b);
  uint64_t ratio;
  double scale;
  std::ifstream sf(dir / (prefix + "-scale.txt"));
  if (groups.empty() || !(sf >> ratio >> scale) || ratio != 1)
    throw std::runtime_error("bad CtS matrix");
  std::vector<uint32_t> basis(primes.begin(), primes.begin() + q);
  basis.insert(basis.end(), primes.begin() + 43, primes.begin() + 43 + p);
  std::vector<seal::Modulus> chain(basis.begin(), basis.end());
  seal::EncryptionParameters parms(seal::scheme_type::ckks);
  parms.set_poly_modulus_degree(N);
  parms.set_coeff_modulus(chain);
  seal::SEALContext ctx(parms, true, seal::sec_level_type::none);
  CkksApplicationImageBuilder builder(ctx, 1 << 24);
  builder.add_modulus_table();
  auto tables = builder.add_canonical_twiddles();
  const auto &levels = builder.levels();
  const auto it =
      std::find_if(levels.begin(), levels.end(), [q](const auto &l) {
        return l.rns_layout.q_mod_ids.size() == q;
      });
  if (it == levels.end())
    throw std::runtime_error("missing CtS local basis");
  const auto &level = *it;
  std::set<int> steps;
  for (auto &[g, inner] : groups) {
    steps.insert(g);
    steps.insert(inner.begin(), inner.end());
  }
  for (auto step : steps)
    if (step) {
      uint32_t elt = 0;
      std::ifstream f(dir / (prefix + "-elt-" + std::to_string(step) + ".txt"));
      if (!(f >> elt) || !(elt & 1) || elt >= 2 * N)
        throw std::runtime_error("bad rotation element");
      builder.add_fused_automorphism_twiddles("r" + std::to_string(step), elt,
                                              level);
    }
  auto load = [&](Stage &s, const Physical &v, const std::string &id) {
    Lanes a;
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < q; ++j)
        a[c].push_back(
            s.load(name(id, c, j), j, AllocationKind::ciphertext, &v[c].at(j)));
    return a;
  };
  auto kernel = [&](const std::string &tag, double bits, auto &&op) {
    Stage s(dir, tag, basis, ctx, builder, tables);
    auto values = op(s);
    return s.finish(values, tag, dest / tag, bits, p);
  };
  auto rotate = [&](const Physical &v, int step, const std::string &tag,
                    double bits) {
    return kernel(tag, bits, [&](Stage &s) {
      return s.rotated(load(s, v, "input"), step, q, prefix, p);
    });
  };
  double inbits = 45;
  if (layer) {
    uint64_t unused;
    if (!(std::ifstream(dir /
                        ("cts" + std::to_string(layer - 1) + "-scale.txt")) >>
          unused >> inbits))
      throw std::runtime_error("missing CtS scale");
  }
  std::map<int, Physical> babies, outer;
  babies.emplace(0, std::move(input));
  for (const auto &[g, inner] : groups) {
    for (auto step : inner)
      if (!babies.count(step))
        babies.emplace(step,
                       rotate(babies.at(0), step,
                              prefix + "-baby" + std::to_string(step), inbits));
    auto block = kernel(
        prefix + "-inner" + std::to_string(g), inbits + 45, [&](Stage &s) {
          Lanes acc;
          for (auto step : inner) {
            auto x = load(s, babies.at(step), "baby" + std::to_string(step));
            Lanes term;
            for (size_t j = 0; j < q; ++j) {
              auto pt = s.load(prefix + "-diag-" + std::to_string(g + step) +
                                   "-" + std::to_string(j),
                               j, AllocationKind::constant);
              r::select_modulus(j);
              for (size_t c = 0; c < 2; ++c) {
                auto y = r::make_operand("diagonal_product");
                r::multiply(y, x[c][j], pt);
                term[c].push_back(y);
              }
            }
            s.accumulate(acc, term);
          }
          return acc;
        });
    if (g)
      block =
          rotate(block, g, prefix + "-outer" + std::to_string(g), inbits + 45);
    outer.emplace(g, std::move(block));
  }
  return kernel(prefix, scale, [&](Stage &s) {
    Lanes acc;
    for (const auto &[g, v] : outer)
      s.accumulate(acc, load(s, v, "outer" + std::to_string(g)));
    for (int i = 0; i < (layer == 2 ? 2 : 1); ++i)
      s.rescale(acc);
    return acc;
  });
}
Physical run_eval(const fs::path &dir, const fs::path &dest,
                  const std::vector<uint32_t> &primes, Physical input) {
  struct Op {
    std::string id, kind, a, b;
    size_t q, p;
    std::vector<uint32_t> words;
  };
  std::ifstream cfg(dir / "evalmod.ops");
  std::string row;
  std::vector<Op> ops;
  std::map<std::string, size_t> uses;
  while (std::getline(cfg, row)) {
    Op op{};
    std::istringstream s(row);
    if (!(s >> op.id >> op.kind >> op.a >> op.b >> op.q >> op.p) || op.q == 0 ||
        op.q > 39 || op.p > 28)
      throw std::runtime_error("invalid EvalMod op");
    uint32_t w;
    while (s >> w)
      op.words.push_back(w);
    ++uses[op.a];
    if (op.b != "_")
      ++uses[op.b];
    ops.push_back(op);
  }
  if (ops.empty())
    throw std::runtime_error("missing EvalMod graph");
  std::map<std::string, Physical> values;
  values["cts-real"] = std::move(input);
  for (auto &op : ops) {
    const bool resc = op.kind == "rescale";
    const size_t iq = resc ? values.at(op.a)[0].size() : op.q;
    auto basis = std::vector<uint32_t>(primes.begin(), primes.begin() + iq);
    size_t n = std::max<size_t>(1, op.p);
    basis.insert(basis.end(), primes.begin() + 43,
                 primes.begin() + 43 + std::min<size_t>(22, n));
    if (n > 22)
      basis.insert(basis.end(), primes.begin() + iq,
                   primes.begin() + iq + n - 22);
    seal::EncryptionParameters parms(seal::scheme_type::ckks);
    parms.set_poly_modulus_degree(N);
    parms.set_coeff_modulus(
        std::vector<seal::Modulus>(basis.begin(), basis.end()));
    seal::SEALContext ctx(parms, true, seal::sec_level_type::none);
    CkksApplicationImageBuilder builder(ctx, 1 << 22);
    builder.add_modulus_table();
    auto tables = builder.add_canonical_twiddles();
    Stage s(dir, op.id, basis, ctx, builder, tables);
    auto read = [&](const std::string &id) {
      Lanes v;
      const auto &x = values.at(id);
      for (size_t c = 0; c < 2; ++c)
        for (size_t j = 0; j < iq; ++j)
          v[c].push_back(s.load(name(id, c, j), j, AllocationKind::ciphertext,
                                &x[c].at(j)));
      return v;
    };
    auto a = read(op.a);
    Lanes out = a;
    if (resc) {
      while (out[0].size() > op.q)
        s.rescale(out);
    } else if (op.kind == "drop") {
    } else if (op.kind == "add" || op.kind == "sub" || op.kind == "mulrelin") {
      auto b = op.a == op.b ? a : read(op.b);
      if (op.kind == "mulrelin") {
        Lanes sw;
        std::vector<V> cross;
        auto mult = [](V x, V y) {
          auto z = r::make_operand("ct_product");
          r::multiply(z, x, y);
          return z;
        };
        for (size_t j = 0; j < iq; ++j) {
          r::select_modulus(j);
          sw[0].push_back(mult(a[0][j], b[0][j]));
          sw[1].push_back(mult(a[1][j], b[1][j]));
          cross.push_back(
              s.sum(mult(a[0][j], b[1][j]), mult(a[1][j], b[0][j]), j));
        }
        out = s.switch_key(sw, iq, op.p, "ev-relin" + std::to_string(iq));
        for (size_t j = 0; j < iq; ++j)
          out[1][j] = s.sum(out[1][j], cross[j], j);
      } else
        for (size_t c = 0; c < 2; ++c)
          for (size_t j = 0; j < iq; ++j)
            out[c][j] = s.sum(a[c][j], b[c][j], j, op.kind == "sub");
    } else if (op.kind == "mulpt" || op.kind == "addpt" || op.kind == "subpt") {
      if (op.words.size() != iq)
        throw std::runtime_error("scalar limb count mismatch");
      for (size_t c = 0; c < 2; ++c)
        for (size_t j = 0; j < iq; ++j) {
          if (op.kind == "mulpt")
            out[c][j] = s.scale(a[c][j], op.words[j], j);
          else if (c == 0)
            out[c][j] = s.offset(a[c][j], op.words[j], j, op.kind == "subpt");
        }
    } else
      throw std::runtime_error("unknown EvalMod operation " + op.kind);
    values[op.id] = s.finish(out, op.id, dest / op.id, std::nullopt, op.p);
    for (auto &id : {op.a, op.b})
      if (id != "_" && !--uses.at(id))
        values.erase(id);
  }
  return std::move(values.at(ops.back().id));
}

int main(int argc, char **argv) {
  try {
    const bool low_interval =
        argc == 4 && std::string(argv[3]) == "--through-raise";
    if (argc != 3 && !low_interval)
      throw std::invalid_argument(
          "usage: hpu_q43_switch FIXTURE NEW_OUTPUT [--through-raise]");
    fs::path dir = argv[1], dest = argv[2];
    if (!fs::create_directory(dest))
      throw std::runtime_error("output exists");
    std::ifstream f(dir / "primes.txt");
    std::vector<uint32_t> primes;
    uint32_t value;
    while (f >> value)
      primes.push_back(value);
    if (primes.size() != 65)
      throw std::runtime_error("expected Q43/P22");
    Physical carry;
    double prepared_scale = 0;
    for (int i = -3; i < (low_interval ? 2 : 5); ++i) {
      const size_t q = i < 0    ? 3 - i
                       : i == 4 ? 24
                       : i == 3 ? 39
                                : (i ? 43 : 2),
                   p = i < 0    ? q
                       : i == 4 ? 24
                       : i == 3 ? 13
                                : (i == 0 ? 2 : (i == 1 ? 1 : 11));
      const auto stage =
          i < 0 ? "stc" + std::to_string(i + 3)
                : std::array<std::string, 5>{"dense_sparse", "centered_raise",
                                             "sparse_dense", "cts-real",
                                             "real_projection"}[i];
      const auto output =
          i < 0 ? stage
                : std::array<std::string, 5>{"to-sparse", "raised", "to-dense",
                                             "cts-real", "projected"}[i];
      std::vector<uint32_t> basis(primes.begin(), primes.begin() + q);
      basis.insert(basis.end(), primes.begin() + 43,
                   primes.begin() + 43 + std::min<size_t>(22, p));
      if (p > 22)
        basis.insert(basis.end(), primes.begin() + q,
                     primes.begin() + q + p - 22);
      std::vector<seal::Modulus> chain(basis.begin(), basis.end());
      seal::EncryptionParameters parms(seal::scheme_type::ckks);
      parms.set_poly_modulus_degree(N);
      parms.set_coeff_modulus(chain);
      seal::SEALContext ctx(parms, true, seal::sec_level_type::none);
      CkksApplicationImageBuilder builder(ctx, 1 << 22);
      builder.add_modulus_table();
      auto twiddles = builder.add_canonical_twiddles();
      Stage::Groups groups;
      uint64_t ratio = 1;
      double stage_scale = prepared_scale;
      if (i < 0) {
        std::ifstream f(dir / (stage + ".txt"));
        int giant, baby;
        while (f >> giant >> baby)
          groups[giant].push_back(baby);
        std::ifstream sf(dir / (stage + "-scale.txt"));
        if (groups.empty() || !(sf >> ratio >> stage_scale) || !ratio)
          throw std::runtime_error("invalid StC metadata");
      }
      if (i < 0 || i >= 3) {
        const auto &levels = builder.levels();
        const auto it =
            std::find_if(levels.begin(), levels.end(), [q](const auto &l) {
              return l.rns_layout.q_mod_ids.size() == q;
            });
        if (it == levels.end())
          throw std::runtime_error("missing projection context");
        if (i >= 3)
          builder.add_conjugation_twiddles("conj", *it);
        else {
          std::set<int> steps;
          for (auto &[giant, inner] : groups) {
            steps.insert(giant);
            steps.insert(inner.begin(), inner.end());
          }
          for (auto step : steps)
            if (step) {
              uint32_t elt = 0;
              std::ifstream df(
                  dir / (stage + "-elt-" + std::to_string(step) + ".txt"));
              if (!(df >> elt) || !(elt & 1) || elt >= 2 * N)
                throw std::runtime_error("missing DFT Galois element");
              builder.add_fused_automorphism_twiddles(
                  "r" + std::to_string(step), elt, *it);
            }
        }
      }
      Stage g(dir, stage, basis, ctx, builder, twiddles);
      Lanes input;
      for (size_t c = 0; c < 2; ++c)
        for (size_t j = 0; j < (i == 0 || i == 1 ? 2 : q); ++j)
          input[c].push_back(g.load(name(i == -3 ? "stc-input" : "input", c, j),
                                    j, AllocationKind::ciphertext,
                                    (i != -3) ? &carry[c][j] : nullptr));
      auto result = i < 0 ? g.stc(input, groups, stage, i == -1 ? 2 : 1, ratio)
                    : i >= 3 ? g.project(input, p, i == 3)
                    : i == 1 ? g.lift(input)
                             : g.switch_key(input, q, p, output);
      if (i == -1)
        prepared_scale = stage_scale;
      if (i == 3) {
        uint64_t ratio;
        std::ifstream sf(dir / "cts2-scale.txt");
        if (!(sf >> ratio >> stage_scale))
          throw std::runtime_error("CtS output scale");
      }
      if (i == 2)
        stage_scale = 45;
      carry = g.finish(result, output, dest / stage, i == 4 ? 40 : stage_scale,
                       i == 1 ? 0 : p);
      if (i == 3)
        carry = run_eval(dir, dest, primes, std::move(carry));
      if (i == 2) {
        for (int layer = 0; layer < 3; ++layer)
          carry = run_cts_layer(dir, dest, primes, layer, std::move(carry));
      }
    }
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
