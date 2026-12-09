// BSGS reference using the supplied encoder, Galois keys and RNSTool.
Ciphertext export_dft(ParametersLiteral literal, const SecretKey &secret,
                      const fs::path &dir, const std::vector<double> &slots,
                      const Ciphertext *raised = nullptr) {
  std::vector<Modulus> allq = literal.q(), allp = literal.p();
  PoseidonContext global(literal);
  CKKSEncoder encoder(global);
  const bool cts = raised != nullptr;
  EvalModPoly poly(global, CosDiscrete, std::exp2(45), 0, 5, 3, 12, 0, 22);
  poly.enable_full_cosine_coefficients();
  const double gain =
      cts ? poly.q_div() / (poly.k() * poly.sc_fac() * poly.q_diff()) : 1.;
  HomomorphicDFTMatrixLiteral dft(cts ? encode : decode, 16, 15, cts ? 42 : 5,
                                  {1, 1, 1}, true, gain, false, 1);
  LinearMatrixGroup matrices;
  dft.create_dynamic(matrices, encoder, std::exp2(cts ? 45 : 40), std::exp2(45),
                     std::exp2(45), 1.);
  if (matrices.rescale_counts() != std::vector<uint32_t>{1, 1, 2})
    throw std::runtime_error("StC scale schedule");
  Ciphertext carry;
  double scale = std::exp2(cts ? 45 : 40);
  size_t q = cts ? 43 : 6;
  for (size_t layer = 0; layer < 3; ++layer) {
    const auto prefix =
        std::string(cts ? "cts" : "stc") + std::to_string(layer);
    const auto &matrix = matrices.data().at(layer);
    const size_t p = cts ? (layer ? 14 : 11) : q;
    literal.set_modulus({allq.begin(), allq.begin() + q},
                        {allp.begin(), allp.begin() + p});
    PoseidonContext ctx(literal);
    auto key = project(secret, ctx, q, p);
    auto id = ctx.crt_context()->first_parms_id();
    Ciphertext x;
    if (!layer && !cts) {
      CKKSEncoder local(ctx);
      Plaintext pt;
      local.encode(slots, id, scale, pt);
      Encryptor(ctx, key).encrypt_symmetric(pt, x);
      dump_cipher(dir, "stc-input", x, ctx);
    } else {
      x.resize(ctx, id, 2);
      x.is_ntt_form() = true;
      x.scale() = scale;
      for (size_t c = 0; c < 2; ++c)
        std::copy_n((layer ? carry : *raised).data(c), q * N, x.data(c));
    }
    auto [index, giants, babies] =
        bsgs_index(matrix.plain_vec, N / 2, matrix.n1);
    const auto drops = matrices.rescale_counts().at(layer);
    std::ofstream config(dir / (prefix + ".txt"));
    std::map<int, GaloisKeys> keys;
    std::set<int> steps(babies.begin(), babies.end());
    steps.insert(giants.begin(), giants.end());
    for (auto step : steps)
      if (step) {
        const auto elt =
            ctx.crt_context()->galois_tool()->get_elt_from_step(step);
        KeyGenerator(ctx, key).create_galois_keys(std::vector<uint32_t>{elt},
                                                  keys[step]);
        std::ofstream(dir / (prefix + "-elt-" + std::to_string(step) + ".txt"))
            << elt;
        const auto &digits =
            keys.at(step).data().at(GaloisKeys::get_index(elt));
        for (size_t d = 0; d < digits.size(); ++d)
          for (size_t c = 0; c < 2; ++c)
            for (size_t j = 0; j < q + p; ++j)
              dump(dir,
                   prefix + "-r" + std::to_string(step) + "-key-" +
                       std::to_string(d) + "-" + std::to_string(c) + "-" +
                       std::to_string(j),
                   digits[d].data().data(c) + j * N,
                   ctx.crt_context()->small_ntt_tables()[j]);
      }
    auto rotated = [&](Ciphertext v, int step) {
      if (step) {
        auto elt = ctx.crt_context()->galois_tool()->get_elt_from_step(step);
        if (p == q)
          KSwitchGHS(ctx).apply_galois_inplace(v, elt, keys.at(step),
                                               MemoryManager::GetPool());
        else
          KSwitchHybrid(ctx).apply_galois_inplace(v, elt, keys.at(step),
                                                  MemoryManager::GetPool());
      }
      return v;
    };
    std::map<int, Ciphertext> baby;
    for (auto step : babies) {
      baby.emplace(step, rotated(x, step));
      if (cts && step)
        dump_cipher(dir, prefix + "-baby" + std::to_string(step), baby.at(step),
                    ctx);
    }
    Ciphertext total;
    auto add = [&](Ciphertext &a, const Ciphertext &b) {
      if (!a.size()) {
        a = b;
        return;
      }
      for (size_t c = 0; c < 2; ++c)
        for (size_t j = 0; j < q; ++j)
          for (size_t k = 0; k < N; ++k)
            a.data(c)[j * N + k] =
                (a.data(c)[j * N + k] + b.data(c)[j * N + k]) % allq[j].value();
    };
    for (auto &[giant, inner] : index) {
      Ciphertext block;
      for (auto b : inner) {
        const auto &pt = matrix.plain_vec.at(giant + b);
        if (pt.coeff_count() != q * N)
          throw std::runtime_error("DFT plaintext level");
        config << giant << ' ' << b << '\n';
        Ciphertext term = baby.at(b);
        for (size_t j = 0; j < q; ++j) {
          dump(dir,
               prefix + "-diag-" + std::to_string(giant + b) + "-" +
                   std::to_string(j),
               pt.data() + j * N, ctx.crt_context()->small_ntt_tables()[j]);
          for (size_t c = 0; c < 2; ++c)
            for (size_t k = 0; k < N; ++k)
              term.data(c)[j * N + k] = term.data(c)[j * N + k] *
                                        pt.data()[j * N + k] % allq[j].value();
        }
        add(block, term);
      }
      if (cts)
        dump_cipher(dir, prefix + "-inner" + std::to_string(giant), block, ctx);
      auto outer = rotated(block, giant);
      if (cts && giant)
        dump_cipher(dir, prefix + "-outer" + std::to_string(giant), outer, ctx);
      add(total, outer);
    }
    scale *= matrix.scale;
    auto data = ctx.crt_context()->first_context_data();
    for (size_t i = 0; i < drops; ++i) {
      for (size_t c = 0; c < 2; ++c)
        data->rns_tool()->divide_and_round_q_last_ntt_inplace(
            util::RNSIter(total.data(c), N),
            ctx.crt_context()->small_ntt_tables(), MemoryManager::GetPool());
      scale /= allq[--q].value();
      data = data->next_context_data();
    }
    uint64_t ratio = 1;
    if (!cts && layer == 2) {
      ratio = std::llround(
          std::exp2(std::round(std::log2(global.crt_context()->q0() / 32.))) /
          scale);
      scale *= ratio;
    }
    carry.resize(ctx, data->parms_id(), 2);
    carry.is_ntt_form() = true;
    carry.scale() = scale;
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < q; ++j) {
        const uint64_t factor = ratio % allq[j].value();
        for (size_t k = 0; k < N; ++k)
          carry.data(c)[j * N + k] =
              total.data(c)[j * N + k] * factor % allq[j].value();
      }
    dump_cipher(dir, prefix, carry, ctx);
    std::ofstream(dir / (prefix + "-scale.txt"))
        << ratio << ' ' << std::setprecision(17) << std::log2(scale) << '\n';
    std::cout << prefix << " Q=" << q
              << " diagonals=" << matrix.plain_vec.size()
              << " bits=" << std::log2(scale) << std::endl;
  }
  return carry;
}
