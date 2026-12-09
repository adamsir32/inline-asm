"""Generate host-only CMake and EvalMod planner adapters from the supplied 6157b3f6 checkout."""
import argparse
from pathlib import Path


def between(text, start, end):
    return text[text.index(start):text.index(end, text.index(start) + len(start))]


def setup(source, dest):
    dest.mkdir(parents=True, exist_ok=False)
    for part in ("src", "third_party", "tests", "cmake"):
        (dest / part).symlink_to(source / part, target_is_directory=True)
    cmake = (source / "CMakeLists.txt").read_text()
    # The CPU library and its dependency list stay under the reference owner's control.
    common = between(cmake, "set(USING_OPENMP", "add_library(poseidon_q43_gpu")
    prefix = """cmake_minimum_required(VERSION 3.18)
project(Q43Host LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
find_package(GMP REQUIRED)
find_package(OpenMP REQUIRED COMPONENTS CXX)
find_package(Threads REQUIRED)
"""
    here = Path(__file__).resolve().parent
    (dest / "CMakeLists.txt").write_text(prefix + common + f"""
add_executable(export_switch_fixture "{here}/export_switch_fixture.cpp" src/q43/secrets.cpp)
target_include_directories(export_switch_fixture PRIVATE "{dest}")
target_link_libraries(export_switch_fixture PRIVATE poseidon_ckks_core)
""")
    adapter(source, dest)


def adapter(source, dest):
    gpu = source / "src/poseidon/gpu"
    evaluator = (gpu / "gpu_evaluator.h").read_text()
    uploader = (gpu / "gpu_uploader.cpp").read_text()
    options = (gpu / "gpu_uploader.h").read_text()
    cpu = (gpu / "gpu_evaluator.cpp").read_text()
    content = """#pragma once
#include "poseidon/gpu/gpu_scale_planner.h"
#include <optional>
#include <functional>
namespace poseidon::gpu {
struct GpuPlaintextData {
    struct {parms_id_type parms_id{}; double scale=0; bool is_ntt_form=false;
            size_t degree=0,q_count=0;} meta;
    std::complex<double> value{};
    bool empty() const {return meta.q_count==0;}
};
struct GpuRelinKeysData {};
"""
    content += between(evaluator, "enum class GpuEvalModPolynomialBasis", "struct GpuBootstrapData")
    content += "struct GpuBootstrapData {\n" + between(evaluator, "    struct EvalModData", "    EvalModData eval_mod;") + "};\n"
    content += between(options, "struct GpuEvalModUploadOptions", "\n};") + "\n};\n"
    content += between(uploader, "struct EvalModSplitNode", "}  // namespace")
    content += between(cpu, "std::vector<GpuEvalModBasisStep> make_gpu_eval_mod_basis_plan(", "GpuEvaluator::GpuEvaluator(")
    plan = between(uploader, "GpuBootstrapData::EvalModData GpuUploader::upload_eval_mod_high_precision", "GpuRelinKeysData GpuUploader::upload_relin_keys")
    plan = plan.replace("GpuUploader::upload_eval_mod_high_precision(", "host_plan(")
    # Preserve the reference planner, retaining the value and scale of each host constant.
    a = plan.index("if (metadata_only)")
    b = plan.index("auto rescale_modulus_product", a)
    plan = plan[:a]+"""GpuPlaintextData result;
        result.meta.parms_id = parms_id_for_q_count(q_count);
        result.meta.scale=scale; result.meta.degree=65536; result.meta.q_count=q_count;
        result.meta.is_ntt_form=true; result.value=value; return result;
    };
    """+plan[b:]
    a = plan.rindex("if (relin_keys != nullptr)")
    b = plan.index("return result;", a)
    plan = plan[:a]+"""if (relin_keys) throw std::invalid_argument("host planner expects no device key");
    """+plan[b:]
    (dest/"host_plan.inc").write_text(content+plan+"\n}\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    setup(args.source.resolve(), args.destination.resolve())

