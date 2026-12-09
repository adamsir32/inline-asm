// Host-only adapter to the recipient-supplied Q43 reference. No secret is
// written.
#include "poseidon/advance/homomorphic_dft.h"
#include "poseidon/advance/homomorphic_mod.h"
#include "poseidon/ckks_encoder.h"
#include "poseidon/decryptor.h"
#include "poseidon/encryptor.h"
#include "poseidon/key/keyswitch_ghs.h"
#include "poseidon/key/keyswitch_hybrid.h"
#include "poseidon/keygenerator.h"
#include "q43/q43_p22.h"
#include "q43/secrets.h"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <random>
#include <set>
#include <stdexcept>
using namespace poseidon;
namespace fs = std::filesystem;
constexpr size_t N = 65536;
bool write_limb_files = true;
using Words = std::vector<uint64_t>;

SecretKey project(const SecretKey &key, const PoseidonContext &ctx, size_t q,
                  size_t p) {
  SecretKey result;
  const auto id = ctx.crt_context()->key_parms_id();
  result.data().resize(ctx, id, (q + p) * N);
  std::copy_n(key.data().data(), q * N, result.data().data());
  const size_t original = std::min<size_t>(p, 22);
  std::copy_n(key.data().data() + 43 * N, original * N,
              result.data().data() + q * N);
  if (p > original)
    std::copy_n(key.data().data() + q * N, (p - original) * N,
                result.data().data() + (q + original) * N);
  result.parms_id() = id;
  return result;
}

void dump(const fs::path &dir, const std::string &name, const uint64_t *ntt,
          const util::NTTTables &table) {
  if (!write_limb_files)
    return;
  Words a(ntt, ntt + N);
  util::inverse_ntt_negacyclic_harvey(a.data(), table);
  std::vector<uint32_t> words(a.begin(), a.end());
  std::ofstream out(dir / (name + ".bin"), std::ios::binary);
  out.exceptions(std::ios::badbit | std::ios::failbit);
  out.write(reinterpret_cast<const char *>(words.data()),
            words.size() * sizeof(uint32_t));
}
void dump_cipher(const fs::path &dir, const std::string &name,
                 const Ciphertext &ct, const PoseidonContext &ctx) {
  for (size_t c = 0; c < 2; ++c)
    for (size_t j = 0; j < ct.coeff_modulus_size(); ++j)
      dump(dir, name + "-" + std::to_string(c) + "-" + std::to_string(j),
           ct.data(c) + j * N, ctx.crt_context()->small_ntt_tables()[j]);
}

Ciphertext switch_reference(const PoseidonContext &ctx, const SecretKey &from,
                            const SecretKey &to, const Ciphertext &in,
                            const fs::path &dir, const std::string &tag) {
  auto key = KeyGenerator(ctx, to).create_switch_key(from, to);
  const size_t q = in.coeff_modulus_size(),
               p = ctx.parameters_literal()->p().size();
  for (size_t d = 0; d < key.data().at(0).size(); ++d)
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < q + p; ++j)
        dump(dir,
             tag + "-key-" + std::to_string(d) + "-" + std::to_string(c) + "-" +
                 std::to_string(j),
             key.data()[0][d].data().data(c) + j * N,
             ctx.crt_context()->small_ntt_tables()[j]);
  // The public relinearization API switches component 2 and adds to (c0,c1).
  // Put the switching operand there and start its second accumulator at zero.
  Ciphertext ct;
  ct.resize(ctx, in.parms_id(), 3);
  ct.is_ntt_form() = true;
  ct.scale() = in.scale();
  std::copy_n(in.data(0), q * N, ct.data(0));
  std::fill_n(ct.data(1), q * N, 0);
  std::copy_n(in.data(1), q * N, ct.data(2));
  RelinKeys wrapper;
  wrapper.parms_id() = key.parms_id();
  wrapper.data() = std::move(key.data());
  if (q == p)
    KSwitchGHS(ctx).relinearize_internal(ct, wrapper, 2,
                                         MemoryManager::GetPool());
  else
    KSwitchHybrid(ctx).relinearize_internal(ct, wrapper, 2,
                                            MemoryManager::GetPool());
  dump_cipher(dir, tag, ct, ctx);
  return ct;
}
Ciphertext lift(const Ciphertext &low, const PoseidonContext &lo,
                const PoseidonContext &hi) {
  const auto &q = hi.parameters_literal()->q();
  Ciphertext out;
  out.resize(hi, hi.crt_context()->first_parms_id(), 2);
  out.is_ntt_form() = true;
  out.scale() = low.scale();
  // Independent exact CRT via Poseidon's RNSBase composition; Q0*Q1 fits one
  // word.
  for (size_t c = 0; c < 2; ++c) {
    Words a(low.data(c), low.data(c) + 2 * N);
    util::inverse_ntt_negacyclic_harvey(util::RNSIter(a.data(), N), 2,
                                        lo.crt_context()->small_ntt_tables());
    auto base = lo.crt_context()->first_context_data()->qp_rns_tool()->base_q();
    base->compose_array(a.data(), N, MemoryManager::GetPool());
    const uint64_t prod = q[0].value() * q[1].value();
    for (size_t j = 0; j < q.size(); ++j) {
      auto *dest = out.data(c) + j * N;
      const auto m = q[j].value();
      for (size_t k = 0; k < N; ++k) {
        if (a[2 * k + 1])
          throw std::runtime_error("invalid Q2 composition");
        auto x = a[2 * k];
        dest[k] = x <= prod / 2 ? x % m : (m - (prod - x) % m) % m;
      }
      util::ntt_negacyclic_harvey(dest,
                                  hi.crt_context()->small_ntt_tables()[j]);
    }
  }
  return out;
}
// Real extraction after CtS and final projection of the actual EvalMod output.
Ciphertext projection_fixture(ParametersLiteral literal,
                              const SecretKey &global, const fs::path &dir,
                              const std::vector<double> &slots,
                              const Ciphertext &input, bool split) {
  auto q = literal.q(), p = literal.p();
  const size_t count = split ? 39 : 24, special = split ? 13 : 24;
  const std::string tag = split ? "cts-real" : "projected";
  if (split)
    p.resize(special);
  else {
    p.push_back(q[24]);
    p.push_back(q[25]);
  }
  q.resize(count);
  literal.set_modulus(q, p);
  PoseidonContext local(literal);
  auto key = project(global, local, count, special);
  CKKSEncoder encoder(local);
  Plaintext pt;
  Ciphertext scaled;
  scaled.resize(local, local.crt_context()->first_parms_id(), 2);
  scaled.is_ntt_form() = true;
  scaled.scale() = input.scale();
  for (size_t c = 0; c < 2; ++c)
    for (size_t j = 0; j < count; ++j)
      for (size_t i = 0; i < N; ++i)
        scaled.data(c)[j * N + i] =
            (split ? 1 : 16) * input.data(c)[j * N + i] % q[j].value();
  constexpr uint32_t elt = 2 * N - 1;
  GaloisKeys galois;
  KeyGenerator(local, key)
      .create_galois_keys(std::vector<uint32_t>{elt}, galois);
  auto &pk = galois.data().at(GaloisKeys::get_index(elt));
  for (size_t d = 0; d < pk.size(); ++d)
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < q.size() + p.size(); ++j)
        dump(dir,
             tag + "-key-" + std::to_string(d) + "-" + std::to_string(c) + "-" +
                 std::to_string(j),
             pk[d].data().data(c) + j * N,
             local.crt_context()->small_ntt_tables()[j]);
  Ciphertext result = scaled;
  if (split)
    KSwitchHybrid(local).apply_galois_inplace(result, elt, galois,
                                              MemoryManager::GetPool());
  else
    KSwitchGHS(local).apply_galois_inplace(result, elt, galois,
                                           MemoryManager::GetPool());
  for (size_t c = 0; c < 2; ++c)
    for (size_t j = 0; j < q.size(); ++j)
      for (size_t i = 0; i < N; ++i)
        result.data(c)[j * N + i] =
            (result.data(c)[j * N + i] + scaled.data(c)[j * N + i]) %
            q[j].value();
  dump_cipher(dir, tag, result, local);
  if (split)
    return result;
  result.scale() = std::exp2(40);
  Decryptor(local, key).decrypt(result, pt);
  std::vector<std::complex<double>> actual;
  encoder.decode(pt, actual);
  const auto metrics = [&](const auto &decoded, double offset,
                           const char *stage) {
    if (decoded.size() != slots.size())
      throw std::runtime_error("slot count");
    double maximum = 0, imaginary = 0;
    long double sum_squared = 0;
    for (size_t i = 0; i < slots.size(); ++i) {
      const double diff = std::abs(decoded[i] - (slots[i] + offset));
      if (!std::isfinite(diff))
        throw std::runtime_error("non-finite slot");
      maximum = std::max(maximum, diff);
      imaginary = std::max(imaginary, std::abs(decoded[i].imag()));
      sum_squared += diff * diff;
    }
    std::cout << std::setprecision(12) << stage << " slots=" << slots.size()
              << " max_complex_error=" << maximum
              << " rmse=" << std::sqrt(sum_squared / slots.size())
              << " max_abs_imag=" << imaginary << std::endl;
    return maximum <= 1e-3;
  };
  const bool refresh_ok = metrics(actual, 0, "full reference");
  // Exercise the refreshed ciphertext at its reported Q24 level and scale.
  Ciphertext next = result;
  Plaintext addend;
  encoder.encode(0.125, next.parms_id(), next.scale(), addend);
  for (size_t j = 0; j < count; ++j)
    for (size_t i = 0; i < N; ++i) {
      const size_t k = j * N + i;
      next.data(0)[k] = (next.data(0)[k] + addend.data()[k]) % q[j].value();
    }
  Decryptor(local, key).decrypt(next, pt);
  encoder.decode(pt, actual);
  const bool continued_ok = metrics(actual, 0.125, "post-refresh add 0.125");
  if (!refresh_ok || !continued_ok)
    throw std::runtime_error("full bootstrap precision threshold");
  return result;
}
#include "dft_fixture.inc"

// The generated planner defines the types consumed by the reference graph.
#include "host_plan.inc"

#include "evalmod_plan.inc"

#include "evalmod_fixture.inc"

int main(int argc, char **argv) {
  try {
    if (argc != 2 && argc != 3)
      throw std::invalid_argument("usage: export_switch_fixture NEW_DIRECTORY "
                                  "[wave|random|one|zero|impulse|boundary]");
    const std::string profile = argc == 3 ? argv[2] : "wave";
    const std::set<std::string> profiles = {"wave", "random",  "one",
                                            "zero", "impulse", "boundary"};
    if (!profiles.count(profile))
      throw std::invalid_argument("unknown slot profile: " + profile);
    write_limb_files = argc == 2;
    std::cout << "slot profile=" << profile << std::endl;
    fs::path dir = argv[1];
    if (!fs::create_directory(dir))
      throw std::runtime_error("directory already exists");
    std::vector<Modulus> q(q43::q_primes.begin(), q43::q_primes.end()),
        p(q43::p_primes.begin(), q43::p_primes.end());
    ParametersLiteral literal(CKKS, 16, 15, 40, 32768, 1, Modulus(0), q, p,
                              sec_level_type::none);
    PoseidonContext full(literal);
    auto dense = q43::make_main_secret(full),
         sparse = q43::make_ephemeral_secret(full, 32);
    literal.set_modulus({q.begin(), q.begin() + 2}, {p.begin(), p.begin() + 2});
    PoseidonContext lo(literal);
    literal.set_modulus(q, {p.begin(), p.begin() + 11});
    PoseidonContext hi(literal);
    auto dl = project(dense, lo, 2, 2), sl = project(sparse, lo, 2, 2);
    auto dh = project(dense, hi, 43, 11), sh = project(sparse, hi, 43, 11);
    std::vector<double> slots(N / 2);
    std::mt19937_64 random(43);
    for (size_t i = 0; i < slots.size(); ++i) {
      if (profile == "wave")
        slots[i] = .3 * std::sin(.07 * i) + .2 * std::cos(.17 * i);
      else if (profile == "random")
        slots[i] = static_cast<double>(random() >> 11) * 0x1p-53 - .5;
      else if (profile == "one")
        slots[i] = 1.;
      else if (profile == "impulse")
        slots[i] = i == 0 ? 1. : 0.;
      else if (profile == "boundary")
        slots[i] = i % 2 == 0 ? -1. : 1.;
    }
    auto stc =
        export_dft(ParametersLiteral(CKKS, 16, 15, 40, 32768, 1, Modulus(0), q,
                                     p, sec_level_type::none),
                   dense, dir, slots);
    auto scale = stc.scale();
    Ciphertext initial;
    initial.resize(lo, lo.crt_context()->first_parms_id(), 2);
    initial.is_ntt_form() = true;
    initial.scale() = scale;
    for (size_t c = 0; c < 2; ++c)
      std::copy_n(stc.data(c), 2 * N, initial.data(c));
    auto ephemeral = switch_reference(lo, dl, sl, initial, dir, "to-sparse");
    auto raised = lift(ephemeral, lo, hi);
    dump_cipher(dir, "raised", raised, hi);
    auto final = switch_reference(hi, sh, dh, raised, dir, "to-dense");
    auto cts =
        export_dft(ParametersLiteral(CKKS, 16, 15, 40, 32768, 1, Modulus(0), q,
                                     p, sec_level_type::none),
                   dense, dir, slots, &final);
    auto recipe = make_eval_plan(full, cts.scale());
    std::ofstream plan(dir / "evalmod-plan.txt");
    describe(recipe, plan);
    auto real = projection_fixture(*full.parameters_literal(), dense, dir,
                                   slots, cts, true);
    auto eval = EvalFixture(full, dense, dir).run(real, recipe);
    projection_fixture(ParametersLiteral(CKKS, 16, 15, 40, 32768, 1, Modulus(0),
                                         q, p, sec_level_type::none),
                       dense, dir, slots, eval, false);
    std::ofstream primes(dir / "primes.txt");
    for (auto &m : q)
      primes << m.value() << '\n';
    for (auto &m : p)
      primes << m.value() << '\n';
    std::cout << "Full reference complete. Post-StC log2 scale "
              << std::log2(scale) << '\n';
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
