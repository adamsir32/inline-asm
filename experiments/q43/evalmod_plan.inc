using EvalPlan = poseidon::gpu::GpuBootstrapData::EvalModData;
EvalPlan make_eval_plan(PoseidonContext &ctx, double input_scale) {
  CKKSEncoder encoder(ctx);
  const double work = std::exp2(45);
  EvalModPoly poly(ctx, CosDiscrete, work, 0, 5, 3, 12, 0, 22);
  poly.enable_full_cosine_coefficients();
  poly.set_level_start(38);
  poseidon::gpu::GpuEvalModUploadOptions opt;
  opt.dynamic_rescale = true;
  opt.polynomial_log_split = 2;
  opt.flat_bsgs_b8 = false;
  opt.virtual_degree_bound = false;
  opt.lead_leaf_resplit = false;
  opt.retain_planned_leaf_scale = false;
  auto plan = [&](const Polynomial *coeff, double base) {
    return poseidon::gpu::host_plan(
        poly, encoder, ctx.crt_context()->parms_id_map().at(38), 0, nullptr,
        parms_id_zero, 1, coeff, true, UINT32_MAX, base, NAN, true, input_scale,
        true, opt);
  };
  const auto native = plan(nullptr, NAN);
  const double seed = std::pow(std::exp2(40) / native.output_scale, 1. / 8.);
  auto coefficients = poly.sine_poly();
  for (auto &v : coefficients.data())
    v *= seed;
  auto folded = plan(&coefficients, poly.sqrt_2pi() * seed);
  if (folded.output_q_count != 24 ||
      folded.output_scale != native.output_scale ||
      folded.polynomial_degree != 22 ||
      folded.double_angle_constants.size() != 3)
    throw std::runtime_error("unexpected Q43 EvalMod plan");
  return folded;
}
void describe(const EvalPlan &plan, std::ostream &out) {
  auto pt = [&](const auto &p) {
    if (!p.empty())
      out << " val=" << p.value << " Q" << p.meta.q_count
          << " logscale=" << std::log2(p.meta.scale);
  };
  out << std::setprecision(17) << "Input";
  pt(plan.input_offset_plaintext);
  out << '\n';
  for (const auto &b : plan.basis_steps) {
    out << "T" << b.output_degree << " " << b.left_degree << "*"
        << b.right_degree << " - " << b.correction_degree
        << " drops=" << b.rescale_count << " alignL=" << b.align_left_operand
        << " operand=";
    pt(b.operand_alignment_plaintext);
    out << " corrAlign=";
    pt(b.correction_alignment_plaintext);
    out << " corr=";
    pt(b.correction_plaintext);
    out << '\n';
  }
  for (size_t i = 0; i < plan.polynomial_blocks.size(); ++i) {
    auto &b = plan.polynomial_blocks[i];
    out << "leaf " << i << " -> Q" << b.output_q_count
        << " drops=" << b.rescale_count;
    for (auto &t : b.terms) {
      out << " T" << t.degree;
      pt(t.coefficient_plaintext);
    }
    out << '\n';
  }
  for (auto &b : plan.polynomial_combine_steps) {
    out << "node " << b.output_node << "=" << b.quotient_node << "*T"
        << b.basis_degree << "+" << b.remainder_node << " -> Q"
        << b.output_q_count << " Qprod=" << b.product_q_count
        << " qdrops=" << b.quotient_rescale_count
        << " rdrops=" << b.remainder_rescale_count << " pAlign=";
    pt(b.product_scale_plaintext);
    out << " rAlign=";
    pt(b.remainder_scale_plaintext);
    out << '\n';
  }
  out << "poly drops=" << plan.polynomial_final_rescale_count
      << " logscale=" << std::log2(plan.polynomial_output_scale) << '\n';
  for (size_t i = 0; i < plan.double_angle_constants.size(); ++i) {
    out << "DA " << i << " drops=" << plan.double_angle_rescale_counts.at(i);
    pt(plan.double_angle_constants.at(i));
    out << '\n';
  }
  out << "native Q" << plan.output_q_count
      << " logscale=" << std::log2(plan.output_scale) << '\n';
}
