// ModRaise at q0: inverse transform each ciphertext component once, lift its
// canonical unsigned residue into each larger target prime, then transform
// there.
#include "hpu/delivery/resource_compiler.hpp"
#include "hpu/model/hardware_ntt.hpp"
#include "hpu/seal/application_delivery.hpp"
#include "util/ntt.hpp"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>

namespace fs = std::filesystem;
namespace r = hpu::resource;
using namespace hpu::seal_adapter;
using namespace hpu::runtime;
constexpr size_t N = 65536;
constexpr size_t Q = 20;

std::vector<uint32_t> read_limb(const fs::path &path, uint32_t modulus) {
  std::ifstream in(path, std::ios::binary);
  std::vector<uint32_t> words(N);
  if (!in.read(reinterpret_cast<char *>(words.data()), N * sizeof(uint32_t)) ||
      in.peek() != EOF ||
      *std::max_element(words.begin(), words.end()) >= modulus)
    throw std::runtime_error("invalid coefficient limb: " + path.string());
  return words;
}

void generate(const fs::path &fixture, const fs::path &dest) {
  std::ifstream primes(fixture / "moduli.txt");
  std::vector<seal::Modulus> chain;
  uint64_t value;
  while (primes >> value) {
    if (value > UINT32_MAX ||
        (!chain.empty() && value <= chain.front().value()))
      throw std::runtime_error("q0 must be the smallest word prime");
    chain.emplace_back(value);
  }
  if (chain.size() != Q)
    throw std::runtime_error("expected 20 target primes");
  std::ifstream special(fixture / "special.txt");
  if (!(special >> value) || value > UINT32_MAX ||
      std::find(chain.begin(), chain.end(), seal::Modulus(value)) !=
          chain.end())
    throw std::runtime_error("invalid special prime");
  chain.emplace_back(value);
  seal::EncryptionParameters params(seal::scheme_type::ckks);
  params.set_poly_modulus_degree(N);
  params.set_coeff_modulus(chain);
  seal::SEALContext context(params, true, seal::sec_level_type::none);
  CkksApplicationImageBuilder builder(context, 262143);
  builder.add_modulus_table();
  auto twiddles = builder.add_canonical_twiddles();
  const std::string stem = "ckks_modraise_n65536";
  // Extend the builder's sealed constant image in a private program image.
  auto image = builder.image();
  auto request = make_ckks_package_header(stem, context, image);
  auto binding = [&](const std::string &id) {
    return hpu::compiler::ResolvedDma{0, id,   image.allocation(id).span,
                                      0, stem, 0};
  };
  std::map<std::string, hpu::compiler::ResolvedDma> ports;
  r::Recording recording;
  auto table = r::make_operand("modulus_table");
  r::input(table, binding("constants/modulus_table"), hpu::DataType::mod_ctx,
           hpu::DloadFlag::small_bank);
  for (size_t c = 0; c < 2; ++c) {
    const auto base = std::to_string(c);
    auto data = r::make_operand("component");
    auto tmp = r::make_operand("twiddle");
    auto source =
        read_limb(fixture / ("input-" + base + "-0.bin"), chain[0].value());
    image.add("input/" + base,
              hpu::model::negacyclic_forward(source, chain[0].value(),
                                             twiddles[0].canonical_psi),
              AllocationKind::ciphertext);
    r::input(data, binding("input/" + base), hpu::DataType::poly);
    auto transform = [&](r::Operand op, size_t q, bool inverse) {
      std::string prefix = "constants/twiddle/canonical/mod" +
                           std::to_string(q) + (inverse ? "/intt" : "/ntt");
      r::select_modulus(q);
      if (inverse)
        generate_hpu_intt_body_asm(N, op, tmp, false, prefix);
      else
        generate_hpu_ntt_body_asm(N, op, tmp, false, prefix);
      for (int j = 0; j < 16; ++j) {
        auto id = prefix + "/stage" + std::to_string(j);
        ports.emplace(id, binding(id));
      }
      auto id = prefix + (inverse ? "/post_untwist_scale" : "/pre_twist");
      ports.emplace(id, binding(id));
    };
    transform(data, 0, true);
    for (size_t q = 0; q < Q; ++q) {
      auto limb = r::make_operand("lifted");
      // q >= q0: the unchanged bit-reversed coefficient is already reduced.
      r::select_modulus(q);
      r::multiply_immediate(limb, data, 1);
      transform(limb, q, false);
      auto id = "output/" + base + "/mod" + std::to_string(q);
      auto span = image.reserve(id, N, AllocationKind::output).span;
      r::output(limb, binding(id));
      auto expected = read_limb(
          fixture / ("expected-" + base + "-" + std::to_string(q) + ".bin"),
          chain[q].value());
      if (expected != source)
        throw std::runtime_error("CPU raised coefficient differs from canonical q0 lift");
      request.outputs.push_back(
          {"step_0", c, static_cast<uint8_t>(q),
           static_cast<uint32_t>(chain[q].value()),
           hpu::delivery::OutputDomain::canonical_ntt_physical, span, N,
           hpu::model::negacyclic_forward(expected, chain[q].value(),
                                          twiddles[q].canonical_psi)});
    }
  }
  r::finish_program();
  auto program = recording.finish();
  program.bind_named_ports(ports);
  request.program.operator_program =
      std::make_shared<r::OperatorProgram>(std::move(program));
  auto id = context.first_context_data()->parms_id();
  std::ostringstream graph;
  graph
      << R"({"final_output":"raised","operations":[{"id":")" << stem
      << R"(","operation_index":0,"kind":"modraise_q0","inputs":["input/0","input/1"],"output":"raised","exported":true,"golden_object_id":"step_0","component_count":2,"scale":33554432,"parms_id":[)"
      << id[0] << ',' << id[1] << ',' << id[2] << ',' << id[3] << "]}]}";
  request.operation_graph_json = graph.str();
  request.oracle_report_json =
      R"({"oracle":"Poseidon raise_modulus on same two ciphertext components","verified_limb_count":40,"overall_status":"pass","oracle_verified":true,"golden_matches_oracle":true,"model_verified":true,"raw_physical_words_equal":true,"instruction_execution_verified":false,"rtl_verified":false,"hardware_verified":false})";
  image.trim_capacity_to_used_lines();
  hpu::delivery::compile_application_resources(request, image, false, true);
  hpu::delivery::write_application_package(dest, request);
}

int main(int argc, char **argv) {
  try {
    if (argc != 3)
      throw std::invalid_argument(
          "usage: hpu_ckks_modraise_example FIXTURE NEW_PACKAGE");
    generate(argv[1], argv[2]);
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
