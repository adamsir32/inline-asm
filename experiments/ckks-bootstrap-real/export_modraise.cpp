// Build against the pinned Poseidon CPU reference. Export public ciphertext
// residues only.
#include "poseidon/encryptor.h"
#include "poseidon/factory/poseidon_factory.h"
#include "poseidon/keygenerator.h"
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
using namespace poseidon;
namespace fs = std::filesystem;

void dump_coefficients(Ciphertext cipher, const fs::path &dir,
                       const char *label) {
  for (size_t c = 0; c < cipher.size(); ++c) {
    cipher[c].dot_to_coeff();
    for (size_t q = 0; q < cipher.coeff_modulus_size(); ++q) {
      std::ofstream out(dir / (std::string(label) + "-" + std::to_string(c) +
                               "-" + std::to_string(q) + ".bin"),
                        std::ios::binary);
      out.exceptions(std::ios::failbit | std::ios::badbit);
      for (size_t i = 0; i < cipher.poly_modulus_degree(); ++i) {
        auto v = cipher.data(c)[q * cipher.poly_modulus_degree() + i];
        if (v > std::numeric_limits<uint32_t>::max())
          throw std::runtime_error("wide residue");
        uint32_t w = static_cast<uint32_t>(v);
        out.write(reinterpret_cast<const char *>(&w), sizeof w);
      }
    }
  }
}

int main(int argc, char **argv) {
  if (argc != 2)
    throw std::invalid_argument("usage: export_modraise NEW_DIR");
  fs::path dir(argv[1]);
  if (!fs::create_directory(dir))
    throw std::runtime_error("output exists");
  ParametersLiteral p{CKKS, 16, 15, 25, 5, 0, 0, {}, {}};
  p.set_log_modulus(std::vector<uint32_t>(20, 32), {32});
  auto factory = PoseidonFactory::get_instance();
  factory->set_device_type(DEVICE_SOFTWARE);
  auto ctx = factory->create_poseidon_context(p);
  auto eval = factory->create_ckks_evaluator(ctx);
  CKKSEncoder encoder(ctx);
  KeyGenerator kg(ctx);
  PublicKey pk;
  kg.create_public_key(pk);
  Encryptor enc(ctx, pk, kg.secret_key());
  Plaintext pt;
  encoder.encode(std::vector<double>(encoder.slot_count(), 1.), p.scale(), pt);
  Ciphertext fresh, low, high;
  enc.encrypt(pt, fresh);
  eval->drop_modulus(fresh, low, uint32_t{1});
  eval->drop_modulus(low, low, uint32_t{0});
  eval->raise_modulus(low, high);
  std::ofstream moduli(dir / "moduli.txt");
  moduli.exceptions(std::ios::badbit | std::ios::failbit);
  for (const auto &q : ctx.crt_context()->first_context_data()->coeff_modulus())
    moduli << q.value() << '\n';
  std::ofstream special(dir / "special.txt");
  special.exceptions(std::ios::badbit | std::ios::failbit);
  special << p.p().at(0).value() << '\n';
  dump_coefficients(low, dir, "input");
  dump_coefficients(high, dir, "expected");
}
