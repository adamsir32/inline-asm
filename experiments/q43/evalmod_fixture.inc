// Each row describes one native HPU subprogram and its live ciphertext
// dependencies.
class EvalFixture {
  using P = poseidon::gpu::GpuPlaintextData;
  struct Node {
    std::string id;
    size_t q;
  };
  using Pair = std::array<Words, 2>;
  PoseidonContext &global;
  const SecretKey &secret;
  fs::path dir;
  const std::vector<Modulus> q, p;
  std::map<std::string, Pair> resident;
  std::ofstream ops;
  size_t next = 0;
  Node publish(const std::string &kind, Node a, Node b, size_t count,
               Pair value, const std::vector<uint32_t> &plain = {},
               size_t special = 0) {
    const auto id = "ev" + std::to_string(next++);
    ops << id << ' ' << kind << ' ' << a.id << ' '
        << (b.id.empty() ? "_" : b.id) << ' ' << count << ' ' << special;
    for (auto scalar : plain)
      ops << ' ' << scalar;
    ops << '\n';
    auto &v = resident[id] = std::move(value);
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < count; ++j)
        dump(dir, id + "-" + std::to_string(c) + "-" + std::to_string(j),
             v[c].data() + j * N, global.crt_context()->small_ntt_tables()[j]);
    return {id, count};
  }
  Pair prefix(Node a, size_t count) const {
    if (count > a.q || !count)
      throw std::runtime_error("EvalMod invalid prefix");
    Pair v;
    for (size_t c = 0; c < 2; ++c)
      v[c].assign(resident.at(a.id)[c].begin(),
                  resident.at(a.id)[c].begin() + count * N);
    return v;
  }
  Node add(Node a, Node b, bool subtract = false) {
    size_t count = std::min(a.q, b.q);
    auto v = prefix(a, count);
    auto &w = resident.at(b.id);
    for (size_t c = 0; c < 2; ++c)
      for (size_t j = 0; j < count; ++j)
        for (size_t k = 0; k < N; ++k) {
          auto i = j * N + k, m = q[j].value();
          v[c][i] = (v[c][i] + (subtract ? m - w[c][i] : w[c][i])) % m;
        }
    return publish(subtract ? "sub" : "add", a, b, count, std::move(v));
  }
  Node plain(Node a, const P &constant, const std::string &kind) {
    size_t count = std::min(a.q, constant.meta.q_count);
    auto v = prefix(a, count);
    CKKSEncoder enc(global);
    Plaintext pt;
    // Use the reference's complex-scalar encoding at its original chain level.
    enc.encode(constant.value, constant.meta.parms_id, constant.meta.scale, pt);
    std::vector<uint32_t> scalars;
    for (size_t j = 0; j < count; ++j) {
      const uint64_t m = q[j].value(), u = pt.data()[j * N];
      if (!std::all_of(pt.data() + j * N, pt.data() + (j + 1) * N,
                       [u](auto v) { return v == u; }))
        throw std::runtime_error(
            "EvalMod plaintext is not constant across NTT lanes");
      scalars.push_back(u);
      for (size_t c = 0; c < 2; ++c)
        for (size_t k = 0; k < N; ++k) {
          auto &x = v[c][j * N + k];
          if (kind == "mulpt")
            x = x * u % m;
          else if (!c)
            x = (x + (kind == "subpt" ? m - u : u)) % m;
        }
    }
    return publish(kind, a, {}, count, std::move(v), scalars);
  }
  Node drop(Node a, size_t count) {
    if (count == a.q)
      return a;
    return publish("drop", a, {}, count, prefix(a, count));
  }
  Node rescale(Node a, size_t drops) {
    if (!drops)
      return a;
    if (drops >= a.q)
      throw std::runtime_error("invalid EvalMod rescale");
    auto v = prefix(a, a.q);
    auto ctx = global.crt_context();
    auto level = ctx->get_context_data(ctx->parms_id_map().at(a.q - 1));
    for (size_t i = 0; i < drops; ++i) {
      for (auto &poly : v)
        level->rns_tool()->divide_and_round_q_last_ntt_inplace(
            util::RNSIter(poly.data(), N), ctx->small_ntt_tables(),
            MemoryManager::GetPool());
      level = level->next_context_data();
    }
    for (auto &poly : v)
      poly.resize((a.q - drops) * N);
    return publish("rescale", a, {}, a.q - drops, std::move(v));
  }
  std::map<size_t, RelinKeys> keys;
  Node multiply(Node a, Node b) {
    const size_t count = std::min(a.q, b.q),
                 special =
                     count <= 28 ? count : (count == 39 ? 13 : (count + 1) / 2);
    std::vector<Modulus> localp(p.begin(),
                                p.begin() + std::min<size_t>(22, special));
    if (special > 22)
      localp.insert(localp.end(), q.begin() + count,
                    q.begin() + count + special - 22);
    auto literal = *global.parameters_literal();
    literal.set_modulus({q.begin(), q.begin() + count}, localp);
    PoseidonContext local(literal);
    auto id = local.crt_context()->first_parms_id();
    Ciphertext ct;
    ct.resize(local, id, 3);
    ct.is_ntt_form() = true;
    ct.scale() = std::exp2(45);
    if (!keys.count(count)) {
      KeyGenerator(local, project(secret, local, count, special))
          .create_relin_keys(keys[count]);
      auto &digits = keys[count].data().at(0);
      for (size_t d = 0; d < digits.size(); ++d)
        for (size_t c = 0; c < 2; ++c)
          for (size_t j = 0; j < count + special; ++j)
            dump(dir,
                 "ev-relin" + std::to_string(count) + "-key-" +
                     std::to_string(d) + "-" + std::to_string(c) + "-" +
                     std::to_string(j),
                 digits[d].data().data(c) + j * N,
                 local.crt_context()->small_ntt_tables()[j]);
    }
    auto &x = resident.at(a.id), &y = resident.at(b.id);
    for (size_t j = 0; j < count; ++j)
      for (size_t k = 0; k < N; ++k) {
        auto i = j * N + k, m = q[j].value();
        ct.data(0)[i] = x[0][i] * y[0][i] % m;
        ct.data(2)[i] = x[1][i] * y[1][i] % m;
        ct.data(1)[i] = (x[0][i] * y[1][i] % m + x[1][i] * y[0][i] % m) % m;
      }
    if (special == count)
      KSwitchGHS(local).relinearize_internal(ct, keys.at(count), 2,
                                             MemoryManager::GetPool());
    else
      KSwitchHybrid(local).relinearize_internal(ct, keys.at(count), 2,
                                                MemoryManager::GetPool());
    Pair out;
    for (size_t c = 0; c < 2; ++c)
      out[c].assign(ct.data(c), ct.data(c) + count * N);
    return publish("mulrelin", a, b, count, std::move(out), {}, special);
  }

public:
  EvalFixture(PoseidonContext &ctx, const SecretKey &sk, const fs::path &dir)
      : global(ctx), secret(sk), dir(dir), q(ctx.parameters_literal()->q()),
        p(ctx.parameters_literal()->p()), ops(dir / "evalmod.ops") {}
  Ciphertext run(const Ciphertext &input, const EvalPlan &plan) {
    Node x{"cts-real", 39};
    for (size_t c = 0; c < 2; ++c)
      resident[x.id][c].assign(input.data(c), input.data(c) + 39 * N);
    std::map<unsigned, Node> basis, nodes;
    basis[1] = plain(x, plan.input_offset_plaintext, "addpt");
    for (auto &s : plan.basis_steps) {
      if (!s.operand_alignment_plaintext.empty() ||
          !s.correction_alignment_plaintext.empty())
        throw std::runtime_error("unexpected alignment in pinned basis");
      auto prod = multiply(basis.at(s.left_degree), basis.at(s.right_degree));
      prod = add(prod, prod);
      if (s.correction_degree)
        prod = add(prod,
                   plain(basis.at(s.correction_degree), s.correction_plaintext,
                         "mulpt"),
                   true);
      else
        prod = plain(prod, s.correction_plaintext, "subpt");
      basis[s.output_degree] = rescale(prod, s.rescale_count);
    }
    for (size_t i = 0; i < plan.polynomial_blocks.size(); ++i) {
      const auto &block = plan.polynomial_blocks[i];
      Node z{};
      for (auto &t : block.terms) {
        if (!t.degree) {
          if (!z.q)
            throw std::runtime_error("constant-only block");
          z = plain(z, t.coefficient_plaintext, "addpt");
        } else {
          auto term =
              plain(basis.at(t.degree), t.coefficient_plaintext, "mulpt");
          z = z.q ? add(z, term) : term;
        }
      }
      nodes[i] = drop(rescale(z, block.rescale_count), block.output_q_count);
    }
    for (auto &c : plan.polynomial_combine_steps) {
      auto prod =
          multiply(rescale(nodes.at(c.quotient_node), c.quotient_rescale_count),
                   basis.at(c.basis_degree));
      if (prod.q != c.product_q_count)
        throw std::runtime_error("combine product level");
      auto rem = rescale(nodes.at(c.remainder_node), c.remainder_rescale_count);
      if (!c.product_scale_plaintext.empty())
        prod = plain(prod, c.product_scale_plaintext, "mulpt");
      if (!c.remainder_scale_plaintext.empty())
        rem = plain(rem, c.remainder_scale_plaintext, "mulpt");
      nodes[c.output_node] = drop(add(prod, rem), c.output_q_count);
    }
    auto z = rescale(nodes.at(plan.polynomial_result_node),
                     plan.polynomial_final_rescale_count);
    for (size_t i = 0; i < 3; ++i) {
      auto square = multiply(z, z);
      z = rescale(plain(add(square, square), plan.double_angle_constants.at(i),
                        "addpt"),
                  plan.double_angle_rescale_counts.at(i));
    }
    if (z.q != 24)
      throw std::runtime_error("EvalMod output level");
    Ciphertext out;
    out.resize(global, global.crt_context()->parms_id_map().at(23), 2);
    out.is_ntt_form() = true;
    out.scale() = plan.output_scale;
    for (size_t c = 0; c < 2; ++c)
      std::copy_n(resident.at(z.id)[c].data(), 24 * N, out.data(c));
    return out;
  }
};
