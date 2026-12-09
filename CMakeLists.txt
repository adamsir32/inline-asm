cmake_minimum_required(VERSION 3.16)

project(inline_asm_codegen LANGUAGES CXX)

include(CTest)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_subdirectory(encode)

set(HPU_TEST_CONFIG
        "${CMAKE_CURRENT_SOURCE_DIR}/config/fhe_test.conf"
        CACHE FILEPATH
        "Legacy fixed-profile HPU instruction/reference demo configuration")

option(HPU_ENABLE_LEGACY_FIXED_PROFILE_TESTS
        "Register original N/Q/P/dnum fixed-profile reference demo tests"
        OFF)

option(HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE
        "Build the optional BFV/BGV/CKKS differential oracle against SEAL"
        OFF)
option(HPU_ENABLE_SEAL_INTEGRATION
        "Build the vendored modified-SEAL CKKS/BFV/BGV integration layer"
        OFF)
option(HPU_ENABLE_TRIDENT_PSI
        "Build the Trident APSI application and its Kuku-dependent tests"
        OFF)
if(HPU_ENABLE_TRIDENT_PSI AND NOT HPU_ENABLE_SEAL_INTEGRATION)
    message(FATAL_ERROR "HPU_ENABLE_TRIDENT_PSI requires HPU_ENABLE_SEAL_INTEGRATION")
endif()
option(HPU_ENABLE_DEPLOYMENT_APPLICATION_TESTS
        "Register N=65536 application package tests (longer host execution)"
        OFF)
set(HPU_RISCV_C_COMPILER "" CACHE FILEPATH
        "Optional RISC-V GCC for target DMA code generation verification")
set(HPU_RISCV_OBJDUMP "" CACHE FILEPATH
        "Optional RISC-V objdump for target DMA code generation verification")
option(HPU_ENABLE_SEAL_BFV_ORACLE
        "Deprecated alias for HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE"
        OFF)
set(HPU_SEAL_SOURCE_DIR
        "${CMAKE_CURRENT_SOURCE_DIR}/third_party/modified-SEAL"
        CACHE PATH
        "Vendored modified-SEAL source tree used by HPU integration targets")

# GCC 8 implements C++17 std::filesystem in a separate runtime library.
# Keep that historical detail behind one transitive compatibility target so
# modern GNU, Clang, and MSVC toolchains retain their normal link lines.
add_library(hpu_filesystem_compat INTERFACE)
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
        AND CMAKE_CXX_COMPILER_VERSION VERSION_LESS 9.0)
    target_link_libraries(hpu_filesystem_compat INTERFACE stdc++fs)
endif()

add_library(hpu_hardware_model STATIC
        src/hpu/model/hardware_ntt.cpp
        src/hpu/model/instruction_executor.cpp
)
target_include_directories(hpu_hardware_model
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(hpu_hardware_model PUBLIC hpu_encode hpu_runtime_core)

add_library(hpu_runtime_core STATIC
        src/hpu/runtime/bank_allocator.cpp
        src/hpu/runtime/application.cpp
        src/hpu/runtime/memory_image.cpp
        src/hpu/runtime/software_executor.cpp
)
add_executable(pir_cpu_encoded_replay test/pir_cpu_encoded_replay.cpp)
target_link_libraries(pir_cpu_encoded_replay PRIVATE hpu_hardware_model)
target_include_directories(hpu_runtime_core
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_library(hpu_compiler_core STATIC
        src/hpu/compiler/resource_ir.cpp
        src/hpu/compiler/ssa_optimization.cpp
        src/hpu/compiler/operator_resources.cpp)
target_include_directories(hpu_compiler_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(hpu_compiler_core PUBLIC hpu_runtime_core hpu_encode)

add_library(hpu_delivery_core STATIC
        src/hpu/delivery/checksum.cpp
        src/hpu/delivery/io.cpp
        src/hpu/delivery/resource_compiler.cpp
        src/hpu/delivery/application_package.cpp)
target_include_directories(hpu_delivery_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(hpu_delivery_core PUBLIC hpu_filesystem_compat hpu_runtime_core hpu_encode hpu_compiler_core hpu_hardware_model)
add_executable(hpu_validate_package src/hpu/delivery/validate_main.cpp)
target_link_libraries(hpu_validate_package PRIVATE hpu_delivery_core)

if(HPU_ENABLE_SEAL_BFV_ORACLE)
    message(DEPRECATION
        "HPU_ENABLE_SEAL_BFV_ORACLE is deprecated; use "
        "HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE instead")
    set(HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE ON CACHE BOOL "" FORCE)
endif()

add_library(hpu_test_config STATIC
        src/config/fhe_test_config.cpp
)
target_include_directories(hpu_test_config
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_definitions(hpu_test_config
        PRIVATE
        HPU_DEFAULT_TEST_CONFIG_PATH="${HPU_TEST_CONFIG}"
)
target_link_libraries(hpu_test_config PUBLIC hpu_filesystem_compat)

add_library(hpu_scheme_encoding STATIC
        src/scheme/detail/integer_encode.cpp
        src/scheme/ckks/encode.cpp
        src/scheme/bgv/encode.cpp
        src/scheme/bfv/encode.cpp
)
target_include_directories(hpu_scheme_encoding
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

add_library(hpu_fhe_codegen STATIC
        src/util/ntt.cpp
        src/util/mm.cpp
        src/util/bconv.cpp
        src/poly/auto.cpp
        src/poly/modup.cpp
        src/poly/moddown.cpp
        src/poly/pmult.cpp
        src/poly/cmult.cpp
        src/operator/keyswitch.cpp
        src/operator/relinearization.cpp
        src/operator/ciphertext_multiply.cpp
        src/operator/rounded_drop_last.cpp
        src/scheme/ckks/rescale.cpp
        src/scheme/ckks/basic_arithmetic.cpp
        src/scheme/ckks/ciphertext_multiply.cpp
        src/scheme/ckks/relinearize.cpp
        src/scheme/ckks/rotate.cpp
        src/scheme/bgv/ciphertext_multiply.cpp
        src/scheme/bgv/keyswitch.cpp
        src/scheme/bgv/basic_arithmetic.cpp
        src/scheme/bgv/modswitch.cpp
        src/scheme/bfv/basic_arithmetic.cpp
        src/scheme/bfv/ciphertext_multiply.cpp
        src/scheme/bfv/modswitch.cpp
        src/scheme/bfv/rotate.cpp
)

target_include_directories(hpu_fhe_codegen
        PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_link_libraries(hpu_fhe_codegen PUBLIC hpu_compiler_core)
execute_process(COMMAND git rev-parse HEAD WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE HPU_PACKAGE_REVISION OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
execute_process(COMMAND git status --porcelain WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    OUTPUT_VARIABLE HPU_PACKAGE_STATUS OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
if(NOT HPU_PACKAGE_REVISION)
    set(HPU_PACKAGE_REVISION "unknown")
    set(HPU_PACKAGE_TREE "unknown")
elseif(HPU_PACKAGE_STATUS)
    set(HPU_PACKAGE_TREE "dirty-at-configure")
else()
    set(HPU_PACKAGE_TREE "clean-at-configure")
endif()
add_executable(hpu_native_kernel_application_example examples/native_kernel_application.cpp)
target_link_libraries(hpu_native_kernel_application_example PRIVATE hpu_fhe_codegen hpu_delivery_core hpu_hardware_model)
target_compile_definitions(hpu_native_kernel_application_example PRIVATE
    HPU_DELIVERY_REVISION="${HPU_PACKAGE_REVISION}"
    HPU_DELIVERY_TREE_STATE="${HPU_PACKAGE_TREE}")
set(HPU_APPLICATION_OUTPUT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/outputs" CACHE PATH
    "Directory for scheme-neutral application packages")
find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_custom_target(hpu_native_kernel_delivery)
    foreach(kernel cmult ntt intt)
        add_custom_target(native_${kernel}_delivery
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_application_package.py
                --example $<TARGET_FILE:hpu_native_kernel_application_example>
                --validator $<TARGET_FILE:hpu_validate_package>
                --output ${HPU_APPLICATION_OUTPUT_ROOT}/native_${kernel}_n8192
                --example-arg=--case --example-arg=${kernel}
            DEPENDS hpu_native_kernel_application_example hpu_validate_package
            VERBATIM)
        add_dependencies(hpu_native_kernel_delivery native_${kernel}_delivery)
    endforeach()
endif()

if(BUILD_TESTING)
    find_package(Threads REQUIRED)
    add_executable(hpu_fixed_executable_test test/fixed_executable_test.cpp)
    target_link_libraries(hpu_fixed_executable_test PRIVATE hpu_encode hpu_filesystem_compat)
    add_test(NAME hpu_fixed_executable_test COMMAND hpu_fixed_executable_test)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND)
        set(target_dma_test_args --generator $<TARGET_FILE:hpu_fixed_executable_test>)
        if(HPU_RISCV_C_COMPILER)
            list(APPEND target_dma_test_args --cc ${HPU_RISCV_C_COMPILER})
        endif()
        if(HPU_RISCV_OBJDUMP)
            list(APPEND target_dma_test_args --objdump ${HPU_RISCV_OBJDUMP})
        endif()
        add_test(NAME hpu_target_dma_codegen_test
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/target_dma_codegen_test.py
                    ${target_dma_test_args})
        set_tests_properties(hpu_target_dma_codegen_test PROPERTIES
            SKIP_RETURN_CODE 77 LABELS target-codegen)
    endif()
    add_executable(hpu_compiler_resources_test test/compiler_resources_test.cpp)
    target_link_libraries(hpu_compiler_resources_test PRIVATE hpu_compiler_core hpu_hardware_model)
    add_test(NAME hpu_compiler_resources_test COMMAND hpu_compiler_resources_test)
    add_executable(hpu_ssa_optimization_test test/ssa_optimization_test.cpp)
    target_link_libraries(hpu_ssa_optimization_test PRIVATE hpu_compiler_core hpu_hardware_model)
    add_test(NAME hpu_ssa_optimization_test COMMAND hpu_ssa_optimization_test)
    add_executable(hpu_native_io_optimization_test test/native_io_optimization_test.cpp)
    target_link_libraries(hpu_native_io_optimization_test PRIVATE hpu_fhe_codegen hpu_compiler_core hpu_hardware_model hpu_delivery_core)
    add_test(NAME hpu_native_io_optimization_test COMMAND hpu_native_io_optimization_test)
    add_executable(hpu_bank_allocator_test test/bank_allocator_test.cpp)
    target_link_libraries(hpu_bank_allocator_test PRIVATE hpu_runtime_core)
    add_test(NAME hpu_bank_allocator_test COMMAND hpu_bank_allocator_test)
    add_executable(hpu_instruction_executor_test test/instruction_executor_test.cpp)
    target_link_libraries(hpu_instruction_executor_test PRIVATE hpu_hardware_model hpu_runtime_core)
    add_test(NAME hpu_instruction_executor_test COMMAND hpu_instruction_executor_test)
    add_executable(delivery_io_test test/delivery_io_test.cpp)
    target_link_libraries(delivery_io_test PRIVATE hpu_delivery_core Threads::Threads)
    add_test(NAME delivery_io_test COMMAND delivery_io_test)
    add_executable(application_package_test test/application_package_test.cpp)
    target_link_libraries(application_package_test PRIVATE hpu_delivery_core)
    add_test(NAME application_package_test COMMAND application_package_test)
    set_tests_properties(delivery_io_test application_package_test PROPERTIES LABELS application-delivery)
    if(Python3_Interpreter_FOUND)
        add_test(NAME verified_pir_psi_delivery_guard_test
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/test/verified_pir_psi_delivery_guard_test.py)
        set_tests_properties(verified_pir_psi_delivery_guard_test
            PROPERTIES LABELS "application-delivery;provenance" TIMEOUT 30)
    endif()
    add_executable(hpu_hardware_ntt_model_test
            test/hardware_ntt_model_test.cpp
    )
    target_link_libraries(hpu_hardware_ntt_model_test
            PRIVATE
            hpu_hardware_model
    )
    add_test(NAME hpu_hardware_ntt_model_test COMMAND hpu_hardware_ntt_model_test)

    add_executable(hpu_runtime_application_test
            test/runtime_application_test.cpp
    )
    target_link_libraries(hpu_runtime_application_test
            PRIVATE
            hpu_runtime_core
    )
    add_test(NAME hpu_runtime_application_test COMMAND hpu_runtime_application_test)

    add_executable(hpu_runtime_software_executor_test
            test/runtime_software_executor_test.cpp
    )
    target_link_libraries(hpu_runtime_software_executor_test
            PRIVATE
            hpu_runtime_core
    )
    add_test(NAME hpu_runtime_software_executor_test
            COMMAND hpu_runtime_software_executor_test)

    add_executable(hpu_bgv_modswitch_ntt_codegen_test
            test/bgv_modswitch_ntt_codegen_test.cpp
    )
    target_link_libraries(hpu_bgv_modswitch_ntt_codegen_test
            PRIVATE
            hpu_fhe_codegen
            hpu_encode
    )
    add_test(NAME hpu_bgv_modswitch_ntt_codegen_test
            COMMAND hpu_bgv_modswitch_ntt_codegen_test)

    add_executable(hpu_bgv_keyswitch_ntt_codegen_test
            test/bgv_keyswitch_ntt_codegen_test.cpp
    )
    target_link_libraries(hpu_bgv_keyswitch_ntt_codegen_test
            PRIVATE
            hpu_fhe_codegen
            hpu_encode
    )
    add_test(NAME hpu_bgv_keyswitch_ntt_codegen_test
            COMMAND hpu_bgv_keyswitch_ntt_codegen_test)

    add_executable(hpu_ckks_application_codegen_test
            test/ckks_application_codegen_test.cpp
    )
    target_link_libraries(hpu_ckks_application_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_ckks_application_codegen_test
            COMMAND hpu_ckks_application_codegen_test)

    add_executable(hpu_ckks_rotate_codegen_test
            test/ckks_rotate_codegen_test.cpp
    )
    target_link_libraries(hpu_ckks_rotate_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_ckks_rotate_codegen_test
            COMMAND hpu_ckks_rotate_codegen_test)

    add_executable(hpu_ckks_standalone_kernels_codegen_test
            test/ckks_standalone_kernels_codegen_test.cpp
    )
    target_link_libraries(hpu_ckks_standalone_kernels_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_ckks_standalone_kernels_codegen_test
            COMMAND hpu_ckks_standalone_kernels_codegen_test)

    add_executable(hpu_ckks_pointwise_codegen_test
            test/ckks_pointwise_codegen_test.cpp
    )
    target_link_libraries(hpu_ckks_pointwise_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_ckks_pointwise_codegen_test
            COMMAND hpu_ckks_pointwise_codegen_test)

    add_executable(hpu_ckks_multilevel_codegen_test
            test/ckks_multilevel_codegen_test.cpp
    )
    target_link_libraries(hpu_ckks_multilevel_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_ckks_multilevel_codegen_test
            COMMAND hpu_ckks_multilevel_codegen_test)

    add_executable(hpu_bfv_rounded_moddown_codegen_test
            test/bfv_rounded_moddown_codegen_test.cpp
    )
    target_link_libraries(hpu_bfv_rounded_moddown_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_bfv_rounded_moddown_codegen_test
            COMMAND hpu_bfv_rounded_moddown_codegen_test)

    add_executable(hpu_bfv_keyswitch_codegen_test
            test/bfv_keyswitch_codegen_test.cpp
    )
    target_link_libraries(hpu_bfv_keyswitch_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_bfv_keyswitch_codegen_test
            COMMAND hpu_bfv_keyswitch_codegen_test)

    add_executable(hpu_bfv_ciphertext_multiply_codegen_test
            test/bfv_ciphertext_multiply_codegen_test.cpp
    )
    target_link_libraries(hpu_bfv_ciphertext_multiply_codegen_test
            PRIVATE
            hpu_fhe_codegen
    )
    add_test(
            NAME hpu_bfv_ciphertext_multiply_codegen_test
            COMMAND hpu_bfv_ciphertext_multiply_codegen_test)

    foreach(INVALID_CONFIG
            invalid_context_overflow
            invalid_num_q
            invalid_plaintext_modulus
            invalid_bgv_batching_modulus
            invalid_composite_plaintext_modulus
            invalid_bfv_num_b)
        add_test(
                NAME hpu_config_rejects_${INVALID_CONFIG}
                COMMAND hpu_reference_vectors
                        ${CMAKE_CURRENT_BINARY_DIR}/config_reject_${INVALID_CONFIG}
                        --config ${CMAKE_CURRENT_SOURCE_DIR}/test/config/${INVALID_CONFIG}.conf
        )
        set_tests_properties(
                hpu_config_rejects_${INVALID_CONFIG}
                PROPERTIES WILL_FAIL TRUE)
    endforeach()

    add_executable(hpu_scheme_encode_self_test
            test/scheme_encode_self_test.cpp
    )
    target_link_libraries(hpu_scheme_encode_self_test
            PRIVATE
            hpu_scheme_encoding
    )
    add_test(NAME hpu_scheme_encode_self_test COMMAND hpu_scheme_encode_self_test)
endif()

if(HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE OR HPU_ENABLE_SEAL_INTEGRATION)
    if(NOT EXISTS "${HPU_SEAL_SOURCE_DIR}/CMakeLists.txt")
        message(FATAL_ERROR
            "SEAL integration requires the vendored source tree at "
            "${HPU_SEAL_SOURCE_DIR}")
    endif()
    set(HPU_SEAL_BASELINE_FILE "${HPU_SEAL_SOURCE_DIR}/HPU_BASELINE.md")
    if(NOT EXISTS "${HPU_SEAL_BASELINE_FILE}")
        message(FATAL_ERROR
            "modified-SEAL is missing its HPU_BASELINE.md provenance record")
    endif()
    file(READ "${HPU_SEAL_BASELINE_FILE}" HPU_SEAL_BASELINE_TEXT)
    set(HPU_SEAL_UPSTREAM_COMMIT
        "96ae20db6649bc7c24e9a34994bedd70f4951f60")
    string(FIND
        "${HPU_SEAL_BASELINE_TEXT}"
        "${HPU_SEAL_UPSTREAM_COMMIT}"
        HPU_SEAL_BASELINE_COMMIT_OFFSET)
    if(HPU_SEAL_BASELINE_COMMIT_OFFSET EQUAL -1)
        message(FATAL_ERROR
            "modified-SEAL provenance does not identify the frozen v4.4.4 base")
    endif()
    set(HPU_SEAL_GIT_COMMIT "${HPU_SEAL_UPSTREAM_COMMIT}")
    set(HPU_SEAL_WORKTREE_STATE "VENDORED_IN_PARENT")
    set(SEAL_EXPERIMENTAL_BFV_NO_SMRQ ON CACHE BOOL "" FORCE)
    set(SEAL_EXPERIMENTAL_BFV_BRANCHLESS_SK ON CACHE BOOL "" FORCE)
    set(SEAL_EXPERIMENTAL_BFV_HPU_32BIT_AUX ON CACHE BOOL "" FORCE)
    set(SEAL_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(SEAL_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SEAL_BUILD_BENCH OFF CACHE BOOL "" FORCE)
    set(SEAL_BUILD_DEPS ON CACHE BOOL "" FORCE)
    set(ZLIB_BUILD_TESTING OFF CACHE BOOL "" FORCE)
    add_subdirectory(
        "${HPU_SEAL_SOURCE_DIR}"
        "${CMAKE_CURRENT_BINARY_DIR}/seal"
        EXCLUDE_FROM_ALL)

    add_library(hpu_seal_ckks STATIC
            src/hpu/seal/application_image.cpp
            src/hpu/seal/bfv_application_image.cpp
            src/hpu/seal/bfv_context.cpp
            src/hpu/seal/bfv_level.cpp
            src/hpu/seal/bfv_software_executor.cpp
            src/hpu/seal/ckks_context.cpp
            src/hpu/seal/ckks_level.cpp
            src/hpu/seal/ckks_metadata.cpp
            src/hpu/seal/automorphism.cpp
            src/hpu/seal/evaluation_key.cpp
            src/hpu/seal/ntt_bridge.cpp
            src/hpu/seal/operation_plan.cpp
            src/hpu/seal/software_executor.cpp
    )
    target_include_directories(hpu_seal_ckks
            PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(hpu_seal_ckks
            PUBLIC
            SEAL::seal
            hpu_hardware_model
            hpu_runtime_core
    )

    add_library(hpu_seal_ckks_codegen STATIC
            src/hpu/seal/evaluator.cpp
            src/hpu/seal/frontend_package.cpp
            src/hpu/seal/bgv_arithmetic_application.cpp
            src/hpu/seal/bgv_operation_plan.cpp
            src/hpu/seal/bgv_keyswitch_application.cpp
            src/hpu/seal/bgv_modswitch_application.cpp
            src/hpu/seal/bgv_software_executor.cpp
            src/hpu/seal/bfv_operation_codegen.cpp
            src/hpu/seal/bfv_operation_plan.cpp
            src/hpu/seal/bfv_operation_relocation.cpp
            src/hpu/seal/bfv_operation_runtime.cpp
            src/hpu/seal/application_delivery.cpp
            src/hpu/seal/operation_codegen.cpp
            src/hpu/seal/operation_relocation.cpp
            src/hpu/seal/operation_runtime.cpp
    )
    target_include_directories(hpu_seal_ckks_codegen
            PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )
    target_link_libraries(hpu_seal_ckks_codegen
            PUBLIC
            hpu_seal_ckks
            hpu_encode
            hpu_fhe_codegen
            hpu_filesystem_compat
            hpu_delivery_core
            hpu_compiler_core
    )
    add_library(hpu_seal_delivery ALIAS hpu_seal_ckks_codegen)

    foreach(frontend_scheme ckks bfv bgv)
        add_executable(hpu_${frontend_scheme}_evaluator_example
            examples/${frontend_scheme}_evaluator_application.cpp)
        target_link_libraries(hpu_${frontend_scheme}_evaluator_example PRIVATE hpu_seal_delivery)
    endforeach()

    add_executable(hpu_ckks_polynomial_example
            examples/ckks_polynomial_x2_plus_one.cpp
    )
    target_link_libraries(hpu_ckks_polynomial_example
            PRIVATE
            hpu_seal_ckks_codegen
    )

    add_executable(hpu_q43_switch examples/q43_switch_application.cpp)
    target_link_libraries(hpu_q43_switch PRIVATE hpu_seal_ckks_codegen)

    add_executable(hpu_ckks_modraise_example examples/ckks_modraise_application.cpp)
    target_link_libraries(hpu_ckks_modraise_example PRIVATE hpu_seal_ckks_codegen)

    add_executable(hpu_ckks_composed_application_example
            examples/ckks_composed_application.cpp
    )
    target_link_libraries(hpu_ckks_composed_application_example
            PRIVATE
            hpu_seal_ckks_codegen
    )

    add_executable(hpu_bgv_plain_chain_example
            examples/bgv_plain_chain_application.cpp
    )
    target_link_libraries(hpu_bgv_plain_chain_example
            PRIVATE
            hpu_seal_ckks_codegen
    )

    add_executable(hpu_bgv_rotate_chain_example
            examples/bgv_rotate_chain_application.cpp
    )
    target_link_libraries(hpu_bgv_rotate_chain_example
            PRIVATE
            hpu_seal_ckks_codegen
    )

    add_executable(hpu_bgv_multiply_chain_example
            examples/bgv_multiply_chain_application.cpp
    )
    target_link_libraries(hpu_bgv_multiply_chain_example
            PRIVATE
            hpu_seal_ckks_codegen
    )
    add_executable(hpu_bgv_composed_application_example examples/bgv_composed_application.cpp)
    target_link_libraries(hpu_bgv_composed_application_example PRIVATE hpu_seal_delivery)

    add_executable(hpu_bfv_multiply_modswitch_example
            examples/bfv_multiply_modswitch_application.cpp
    )
    target_link_libraries(hpu_bfv_multiply_modswitch_example
            PRIVATE
            hpu_seal_ckks_codegen
            hpu_filesystem_compat
    )

    add_executable(hpu_bfv_rotation_example
            examples/bfv_rotation_application.cpp
    )
    target_link_libraries(hpu_bfv_rotation_example
            PRIVATE
            hpu_seal_ckks_codegen
            hpu_filesystem_compat
    )

    add_executable(hpu_bfv_sealpir_2d_concentrated_example
            examples/bfv_sealpir_2d_application.cpp
    )
    target_link_libraries(hpu_bfv_sealpir_2d_concentrated_example
            PRIVATE hpu_seal_delivery hpu_filesystem_compat)

    if(HPU_ENABLE_TRIDENT_PSI)
        find_package(Kuku 2.1 CONFIG REQUIRED)
        add_executable(hpu_bfv_apsi_concentrated_example
                examples/bfv_apsi_concentrated_application.cpp)
        target_link_libraries(hpu_bfv_apsi_concentrated_example
                PRIVATE hpu_seal_delivery hpu_filesystem_compat Kuku::kuku)
    endif()

    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(HPU_APPLICATION_OUTPUT_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/outputs" CACHE PATH
        "Directory for scheme-neutral application packages")
    target_compile_definitions(hpu_seal_ckks_codegen PRIVATE
        HPU_DELIVERY_REVISION="${HPU_PACKAGE_REVISION}"
        HPU_DELIVERY_TREE_STATE="${HPU_PACKAGE_TREE}")
    add_custom_target(hpu_io_benchmark
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/benchmark_io.py
            --build-dir ${CMAKE_BINARY_DIR}
            --output-root ${HPU_APPLICATION_OUTPUT_ROOT}/io_benchmark
        DEPENDS hpu_ckks_evaluator_example hpu_bfv_evaluator_example hpu_bgv_evaluator_example hpu_validate_package
        COMMENT "Benchmarking N=8192, Q=4, P=1 application DMA IO"
        VERBATIM)
    add_custom_target(hpu_ckks_delivery)
    add_custom_target(hpu_bfv_delivery)
    add_custom_target(hpu_bgv_delivery)
    add_custom_target(hpu_fhe_delivery)
    add_custom_target(hpu_fhe_deployment_delivery)
    add_custom_target(hpu_frontend_delivery)
    add_custom_target(hpu_frontend_deployment_delivery)
    add_custom_target(hpu_frontend_diagnostic_delivery)
    add_custom_target(hpu_frontend_deployment_diagnostic_delivery)
    add_dependencies(hpu_fhe_deployment_delivery ckks_polynomial_x2_plus_one_delivery)
    add_dependencies(hpu_fhe_delivery hpu_ckks_delivery hpu_bfv_delivery hpu_bgv_delivery)
    function(hpu_application_delivery scheme case_name example)
        set(example_arguments)
        set(test_arguments)
        if(ARGC GREATER 3)
            set(example_arguments --example-arg=--degree --example-arg=${ARGV3})
            set(test_arguments --degree ${ARGV3})
        endif()
        add_custom_target(${case_name}_delivery
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_application_package.py
                --example $<TARGET_FILE:${example}>
                --validator $<TARGET_FILE:hpu_validate_package>
                --output ${HPU_APPLICATION_OUTPUT_ROOT}/${case_name}
                ${example_arguments}
            DEPENDS ${example} hpu_validate_package
            COMMENT "Generating ${scheme} application package: ${case_name}"
            VERBATIM)
        if(ARGC GREATER 3)
            add_dependencies(hpu_fhe_deployment_delivery ${case_name}_delivery)
        else()
            add_dependencies(hpu_${scheme}_delivery ${case_name}_delivery)
        endif()
        if(BUILD_TESTING AND (ARGC EQUAL 3 OR HPU_ENABLE_DEPLOYMENT_APPLICATION_TESTS))
            # Preserve existing CI test names while using isolated temporary directories.
            set(delivery_test_name ${case_name}_delivery_test)
            if(ARGC EQUAL 3 AND (example STREQUAL "hpu_ckks_composed_application_example" OR
               example STREQUAL "hpu_bfv_multiply_modswitch_example" OR
               example STREQUAL "hpu_bfv_rotation_example"))
                set(delivery_test_name ${example}_artifacts)
            endif()
            add_test(NAME ${delivery_test_name}
                COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/application_delivery_test.py
                    $<TARGET_FILE:${example}> $<TARGET_FILE:hpu_validate_package> ${scheme} ${test_arguments})
            set_tests_properties(${delivery_test_name} PROPERTIES LABELS application-delivery)
            if(ARGC GREATER 3)
                set_tests_properties(${delivery_test_name} PROPERTIES LABELS "application-delivery;application-deployment" RUN_SERIAL TRUE)
            endif()
        endif()
    endfunction()
    hpu_application_delivery(ckks ckks_polynomial_x2_plus_one hpu_ckks_polynomial_example)
    hpu_application_delivery(ckks ckks_composed_application hpu_ckks_composed_application_example)
    hpu_application_delivery(bfv bfv_multiply_modswitch_application hpu_bfv_multiply_modswitch_example)
    hpu_application_delivery(bfv bfv_rotation_application hpu_bfv_rotation_example)
    hpu_application_delivery(bgv bgv_plain_chain hpu_bgv_plain_chain_example)
    hpu_application_delivery(bgv bgv_rotate_chain hpu_bgv_rotate_chain_example)
    hpu_application_delivery(bgv bgv_multiply_chain hpu_bgv_multiply_chain_example)
    hpu_application_delivery(bgv bgv_composed_application hpu_bgv_composed_application_example)

    add_custom_target(bfv_sealpir_2d_concentrated_small_delivery
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/sealpir_2d_delivery_test.py
            --example $<TARGET_FILE:hpu_bfv_sealpir_2d_concentrated_example>
            --validator $<TARGET_FILE:hpu_validate_package>
            --output ${HPU_APPLICATION_OUTPUT_ROOT}/bfv_sealpir_2d_concentrated_small
            --profile small --record-index 127
        DEPENDS hpu_bfv_sealpir_2d_concentrated_example hpu_validate_package
        COMMENT "Generating concentrated two-package BFV SealPIR delivery: small profile"
        VERBATIM)

    # Full generation is explicit because it records the complete 86x85 graph and
    # produces large ST artifacts even though only two packages are emitted.
    add_custom_target(bfv_sealpir_2d_concentrated_full_delivery
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/sealpir_2d_delivery_test.py
            --example $<TARGET_FILE:hpu_bfv_sealpir_2d_concentrated_example>
            --validator $<TARGET_FILE:hpu_validate_package>
            --output ${HPU_APPLICATION_OUTPUT_ROOT}/bfv_sealpir_2d_concentrated_full
            --profile full --record-index 65535
        DEPENDS hpu_bfv_sealpir_2d_concentrated_example hpu_validate_package
        COMMENT "Generating concentrated two-package BFV SealPIR delivery: full 86x85 profile"
        VERBATIM)

    add_custom_target(bfv_sealpir_2d_concentrated_trident_delivery
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/sealpir_2d_delivery_test.py
            --example $<TARGET_FILE:hpu_bfv_sealpir_2d_concentrated_example>
            --validator $<TARGET_FILE:hpu_validate_package>
            --output ${HPU_APPLICATION_OUTPUT_ROOT}/bfv_sealpir_2d_concentrated_trident
            --profile trident --record-index 65535
        DEPENDS hpu_bfv_sealpir_2d_concentrated_example hpu_validate_package
        COMMENT "Generating two-package BFV PIR delivery: Trident 65536x288 N=8192 profile"
        VERBATIM)

    if(HPU_ENABLE_TRIDENT_PSI)
    add_custom_target(bfv_apsi_concentrated_small_delivery
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_concentrated_delivery_test.py
            --example $<TARGET_FILE:hpu_bfv_apsi_concentrated_example>
            --validator $<TARGET_FILE:hpu_validate_package>
            --output ${HPU_APPLICATION_OUTPUT_ROOT}/bfv_apsi_concentrated_small
            --profile small --scenario multi
        DEPENDS hpu_bfv_apsi_concentrated_example hpu_validate_package
        COMMENT "Generating one-package APSI-compatible BFV PSI delivery: small profile"
        VERBATIM)

    # The medium profile retains the official APSI 1M-1024-com table,
    # source-power and Paterson-Stockmeyer structure. It is explicit because it
    # compiles a materially larger graph and set-preprocessing workload.
    add_custom_target(bfv_apsi_concentrated_medium_delivery
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_concentrated_delivery_test.py
            --example $<TARGET_FILE:hpu_bfv_apsi_concentrated_example>
            --validator $<TARGET_FILE:hpu_validate_package>
            --output ${HPU_APPLICATION_OUTPUT_ROOT}/bfv_apsi_concentrated_medium
            --profile medium --scenario multi
        DEPENDS hpu_bfv_apsi_concentrated_example hpu_validate_package
        COMMENT "Generating one-package APSI-compatible BFV PSI delivery: medium PS profile"
        VERBATIM)

    add_custom_target(bfv_apsi_concentrated_target_delivery
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_concentrated_delivery_test.py
            --example $<TARGET_FILE:hpu_bfv_apsi_concentrated_example>
            --validator $<TARGET_FILE:hpu_validate_package>
            --output ${HPU_APPLICATION_OUTPUT_ROOT}/bfv_apsi_concentrated_target
            --profile target --scenario multi
        DEPENDS hpu_bfv_apsi_concentrated_example hpu_validate_package
        COMMENT "Generating partitioned BFV PSI delivery: 1M sender and 1024 receiver items"
        VERBATIM)

    endif()

    if(BUILD_TESTING)
        add_executable(pir_physical_binding_test test/pir_physical_binding_test.cpp)
        target_link_libraries(pir_physical_binding_test PRIVATE hpu_runtime_core)
        add_test(NAME pir_physical_binding_test COMMAND pir_physical_binding_test)
        set_tests_properties(pir_physical_binding_test
            PROPERTIES LABELS "sealpir-2d;binding" TIMEOUT 30)
        foreach(sealpir_record 0 8 9 64 127)
            add_test(NAME hpu_bfv_sealpir_2d_concentrated_small_record_${sealpir_record}
                COMMAND hpu_bfv_sealpir_2d_concentrated_example
                    --profile small --record-index ${sealpir_record})
            set_tests_properties(hpu_bfv_sealpir_2d_concentrated_small_record_${sealpir_record}
                PROPERTIES LABELS "sealpir-2d;application;concentrated" RUN_SERIAL TRUE TIMEOUT 900)
        endforeach()
        add_test(NAME bfv_sealpir_2d_concentrated_small_delivery_test
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/sealpir_2d_delivery_test.py
                --example $<TARGET_FILE:hpu_bfv_sealpir_2d_concentrated_example>
                --validator $<TARGET_FILE:hpu_validate_package>
                --output ${CMAKE_CURRENT_BINARY_DIR}/sealpir_2d_concentrated_delivery_test
                --profile small --record-index 127)
        set_tests_properties(bfv_sealpir_2d_concentrated_small_delivery_test
            PROPERTIES LABELS "application-delivery;sealpir-2d;concentrated" RUN_SERIAL TRUE TIMEOUT 1200)
        add_test(NAME bfv_sealpir_2d_concentrated_seed_manifest_test
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/sealpir_2d_delivery_test.py
                --example $<TARGET_FILE:hpu_bfv_sealpir_2d_concentrated_example>
                --validator $<TARGET_FILE:hpu_validate_package>
                --output ${CMAKE_CURRENT_BINARY_DIR}/sealpir_2d_seed_manifest_test
                --profile small --record-index 9 --test-database-seed 305419896)
        set_tests_properties(bfv_sealpir_2d_concentrated_seed_manifest_test
            PROPERTIES LABELS "application-delivery;sealpir-2d;seed-manifest" RUN_SERIAL TRUE TIMEOUT 1200)
        add_test(NAME hpu_bfv_sealpir_stage0_readback_adapter
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/test/sealpir_stage0_readback_test.py
                --example $<TARGET_FILE:hpu_bfv_sealpir_2d_concentrated_example>)
        set_tests_properties(hpu_bfv_sealpir_stage0_readback_adapter
            PROPERTIES LABELS "sealpir-2d;application;readback-adapter" RUN_SERIAL TRUE TIMEOUT 900)

        if(HPU_ENABLE_TRIDENT_PSI)
        foreach(apsi_scenario empty single multi boundary)
            add_test(NAME hpu_bfv_apsi_concentrated_small_${apsi_scenario}
                COMMAND hpu_bfv_apsi_concentrated_example
                    --profile small --scenario ${apsi_scenario})
            set_tests_properties(hpu_bfv_apsi_concentrated_small_${apsi_scenario}
                PROPERTIES LABELS "apsi;application;concentrated" RUN_SERIAL TRUE TIMEOUT 1800)
        endforeach()
        foreach(apsi_collision collision-first collision-second collision-miss)
            add_test(NAME hpu_bfv_apsi_small_${apsi_collision}
                COMMAND hpu_bfv_apsi_concentrated_example
                    --profile small --scenario ${apsi_collision} --match-mode trident)
            set_tests_properties(hpu_bfv_apsi_small_${apsi_collision}
                PROPERTIES LABELS "apsi;application;kuku-two-roots" RUN_SERIAL TRUE TIMEOUT 1800)
        endforeach()
        add_test(NAME bfv_apsi_concentrated_small_delivery_test
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_concentrated_delivery_test.py
                --example $<TARGET_FILE:hpu_bfv_apsi_concentrated_example>
                --validator $<TARGET_FILE:hpu_validate_package>
                --output ${CMAKE_CURRENT_BINARY_DIR}/apsi_concentrated_delivery_test
                --profile small --scenario multi)
        set_tests_properties(bfv_apsi_concentrated_small_delivery_test
            PROPERTIES LABELS "application-delivery;apsi;concentrated" RUN_SERIAL TRUE TIMEOUT 2400)

        add_test(NAME hpu_bfv_apsi_trident_small_multi
            COMMAND hpu_bfv_apsi_concentrated_example
                --profile small --scenario multi --match-mode trident)
        set_tests_properties(hpu_bfv_apsi_trident_small_multi
            PROPERTIES LABELS "apsi;application;trident-regression" RUN_SERIAL TRUE TIMEOUT 1800)
        foreach(apsi_fixture truncation cross_felt)
            add_test(NAME hpu_bfv_apsi_trident_small_${apsi_fixture}
                COMMAND hpu_bfv_apsi_concentrated_example --profile small
                    --match-mode trident
                    --test-input ${CMAKE_CURRENT_SOURCE_DIR}/test/fixtures/apsi_trident/${apsi_fixture}.input)
            set_tests_properties(hpu_bfv_apsi_trident_small_${apsi_fixture}
                PROPERTIES LABELS "apsi;application;trident-regression" RUN_SERIAL TRUE TIMEOUT 1800)
        endforeach()
        add_test(NAME hpu_bfv_apsi_trident_native_cross_felt
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_trident_cross_felt_test.py
                --example $<TARGET_FILE:hpu_bfv_apsi_concentrated_example>
                --fixture ${CMAKE_CURRENT_SOURCE_DIR}/test/fixtures/apsi_trident/cross_felt_native.input)
        set_tests_properties(hpu_bfv_apsi_trident_native_cross_felt
            PROPERTIES LABELS "apsi;application;trident-regression" RUN_SERIAL TRUE TIMEOUT 2400)
        add_test(NAME hpu_bfv_apsi_trident_duplicate_input
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_trident_duplicate_input_test.py
                --example $<TARGET_FILE:hpu_bfv_apsi_concentrated_example>)
        set_tests_properties(hpu_bfv_apsi_trident_duplicate_input
            PROPERTIES LABELS "apsi;application;trident-regression" RUN_SERIAL TRUE TIMEOUT 180)
        add_test(NAME hpu_bfv_apsi_senderdb_driver_failures
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/test/apsi_trident_senderdb_differential_self_test.py)
        set_tests_properties(hpu_bfv_apsi_senderdb_driver_failures
            PROPERTIES LABELS "apsi;application;trident-regression" TIMEOUT 30)
        endif()
    endif()
    hpu_application_delivery(ckks ckks_composed_application_n65536 hpu_ckks_composed_application_example 65536)
    hpu_application_delivery(bfv bfv_multiply_modswitch_application_n65536 hpu_bfv_multiply_modswitch_example 65536)
    hpu_application_delivery(bfv bfv_rotation_application_n65536 hpu_bfv_rotation_example 65536)
    hpu_application_delivery(bgv bgv_plain_chain_n65536 hpu_bgv_plain_chain_example 65536)
    hpu_application_delivery(bgv bgv_rotate_chain_n65536 hpu_bgv_rotate_chain_example 65536)
    hpu_application_delivery(bgv bgv_multiply_chain_n65536 hpu_bgv_multiply_chain_example 65536)
    hpu_application_delivery(bgv bgv_composed_application_n65536 hpu_bgv_composed_application_example 65536)

    foreach(frontend_scheme ckks bfv bgv)
        foreach(frontend_degree 128 65536)
            set(frontend_case ${frontend_scheme}_evaluator_application)
            set(frontend_group hpu_frontend)
            if(frontend_degree EQUAL 65536)
                string(APPEND frontend_case _n65536)
                string(APPEND frontend_group _deployment)
            endif()
            foreach(frontend_mode strict diagnostic)
                set(frontend_target ${frontend_case}_delivery)
                set(frontend_output ${frontend_case})
                set(frontend_args)
                if(frontend_mode STREQUAL diagnostic)
                    set(frontend_target ${frontend_case}_diagnostic_delivery)
                    string(APPEND frontend_output _diagnostic)
                    set(frontend_args --example-arg=--allow-unverified-instruction-model)
                endif()
                add_custom_target(${frontend_target}
                    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_application_package.py
                        --example $<TARGET_FILE:hpu_${frontend_scheme}_evaluator_example>
                        --validator $<TARGET_FILE:hpu_validate_package>
                        --output ${HPU_APPLICATION_OUTPUT_ROOT}/${frontend_output}
                        --example-arg=--degree --example-arg=${frontend_degree} ${frontend_args}
                    DEPENDS hpu_${frontend_scheme}_evaluator_example hpu_validate_package
                    COMMENT "Generating ${frontend_mode} frontend package: ${frontend_output}"
                    VERBATIM)
                if(frontend_mode STREQUAL diagnostic)
                    add_dependencies(${frontend_group}_diagnostic_delivery ${frontend_target})
                else()
                    add_dependencies(${frontend_group}_delivery ${frontend_target})
                endif()
            endforeach()
            if(BUILD_TESTING AND (frontend_degree EQUAL 128 OR HPU_ENABLE_DEPLOYMENT_APPLICATION_TESTS))
                add_test(NAME ${frontend_case}_strict_delivery_test
                    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/application_delivery_test.py
                        $<TARGET_FILE:hpu_${frontend_scheme}_evaluator_example> $<TARGET_FILE:hpu_validate_package>
                        ${frontend_scheme} --degree ${frontend_degree})
                set_tests_properties(${frontend_case}_strict_delivery_test PROPERTIES LABELS "application-delivery;frontend")
            endif()
        endforeach()
    endforeach()

    if(BUILD_TESTING)
        add_executable(hpu_seal_evaluator_test test/seal_evaluator_test.cpp)
        target_link_libraries(hpu_seal_evaluator_test PRIVATE hpu_seal_delivery)
        add_test(NAME hpu_seal_evaluator_test
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test/seal_evaluator_package_test.py
                $<TARGET_FILE:hpu_seal_evaluator_test> $<TARGET_FILE:hpu_validate_package>)
        add_executable(hpu_seal_evaluator_coverage_test test/seal_evaluator_coverage_test.cpp)
        target_link_libraries(hpu_seal_evaluator_coverage_test PRIVATE hpu_seal_delivery)
        add_test(NAME hpu_seal_evaluator_coverage_test COMMAND hpu_seal_evaluator_coverage_test)
        add_executable(hpu_seal_ckks_keyswitch_instruction_test
            test/seal_ckks_keyswitch_instruction_test.cpp)
        target_link_libraries(hpu_seal_ckks_keyswitch_instruction_test PRIVATE hpu_seal_ckks_codegen)
        add_test(NAME hpu_seal_ckks_keyswitch_instruction_test
            COMMAND hpu_seal_ckks_keyswitch_instruction_test)
        add_executable(hpu_seal_bgv_operation_plan_test test/seal_bgv_operation_plan_test.cpp)
        target_link_libraries(hpu_seal_bgv_operation_plan_test PRIVATE hpu_seal_delivery)
        add_test(NAME hpu_seal_bgv_operation_plan_test COMMAND hpu_seal_bgv_operation_plan_test)
        add_test(NAME hpu_bgv_composed_application_example COMMAND hpu_bgv_composed_application_example)
        add_executable(hpu_seal_application_delivery_test test/seal_application_delivery_test.cpp)
        target_link_libraries(hpu_seal_application_delivery_test PRIVATE hpu_seal_delivery)
        add_test(NAME hpu_seal_application_delivery_test COMMAND hpu_seal_application_delivery_test)
        set_tests_properties(hpu_seal_application_delivery_test PROPERTIES LABELS application-delivery)
        add_test(NAME hpu_bgv_plain_chain_example
                COMMAND hpu_bgv_plain_chain_example)
        add_test(NAME hpu_bgv_rotate_chain_example
                COMMAND hpu_bgv_rotate_chain_example)
        add_test(NAME hpu_bgv_multiply_chain_example
                COMMAND hpu_bgv_multiply_chain_example)

        add_executable(hpu_seal_bgv_plain_operation_plan_test
                test/seal_bgv_plain_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_plain_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_plain_operation_plan_test
                COMMAND hpu_seal_bgv_plain_operation_plan_test)

        add_executable(hpu_seal_bgv_software_executor_test
                test/seal_bgv_software_executor_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_software_executor_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_software_executor_test
                COMMAND hpu_seal_bgv_software_executor_test)

        add_executable(hpu_seal_bgv_rotation_application_test
                test/seal_bgv_rotation_application_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_rotation_application_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_rotation_application_test
                COMMAND hpu_seal_bgv_rotation_application_test)

        add_executable(hpu_seal_bgv_arithmetic_application_test
                test/seal_bgv_arithmetic_application_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_arithmetic_application_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_arithmetic_application_test
                COMMAND hpu_seal_bgv_arithmetic_application_test)

        add_executable(hpu_seal_bgv_multiply_relinearize_application_test
                test/seal_bgv_multiply_relinearize_application_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_multiply_relinearize_application_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_multiply_relinearize_application_test
                COMMAND hpu_seal_bgv_multiply_relinearize_application_test)
        add_test(NAME hpu_seal_bgv_multiply_relinearize_target_capacity_test
                COMMAND hpu_seal_bgv_multiply_relinearize_application_test --target-degree)

        add_executable(hpu_seal_bgv_keyswitch_application_test
                test/seal_bgv_keyswitch_application_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_keyswitch_application_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_keyswitch_application_test
                COMMAND hpu_seal_bgv_keyswitch_application_test)
        add_test(NAME hpu_seal_bgv_keyswitch_target_capacity_test
                COMMAND hpu_seal_bgv_keyswitch_application_test --target-degree)

        add_executable(hpu_seal_bgv_modswitch_application_test
                test/seal_bgv_modswitch_application_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_modswitch_application_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(NAME hpu_seal_bgv_modswitch_application_test
                COMMAND hpu_seal_bgv_modswitch_application_test)

        add_executable(hpu_seal_bgv_modswitch_ntt_test
                test/seal_bgv_modswitch_ntt_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_modswitch_ntt_test
                PRIVATE
                hpu_fhe_codegen
                hpu_hardware_model
                SEAL::seal
        )
        add_test(NAME hpu_seal_bgv_modswitch_ntt_test
                COMMAND hpu_seal_bgv_modswitch_ntt_test)

        add_executable(hpu_seal_bgv_keyswitch_ntt_test
                test/seal_bgv_keyswitch_ntt_test.cpp
        )
        target_link_libraries(hpu_seal_bgv_keyswitch_ntt_test
                PRIVATE
                SEAL::seal
        )
        add_test(NAME hpu_seal_bgv_keyswitch_ntt_test
                COMMAND hpu_seal_bgv_keyswitch_ntt_test)

        add_test(
                NAME hpu_ckks_composed_application_example
                COMMAND hpu_ckks_composed_application_example)

        add_test(
                NAME hpu_bfv_multiply_modswitch_example
                COMMAND hpu_bfv_multiply_modswitch_example)

        add_test(
                NAME hpu_bfv_rotation_example
                COMMAND hpu_bfv_rotation_example)

        add_executable(hpu_seal_ckks_context_test
                test/seal_ckks_context_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_context_test
                PRIVATE
                hpu_seal_ckks
                hpu_fhe_codegen
        )
        add_test(NAME hpu_seal_ckks_context_test COMMAND hpu_seal_ckks_context_test)

        add_executable(hpu_seal_bfv_context_test
                test/seal_bfv_context_test.cpp
        )
        target_link_libraries(hpu_seal_bfv_context_test
                PRIVATE
                hpu_seal_ckks
                hpu_fhe_codegen
        )
        add_test(NAME hpu_seal_bfv_context_test COMMAND hpu_seal_bfv_context_test)

        add_executable(hpu_seal_bfv_application_image_test
                test/seal_bfv_application_image_test.cpp
        )
        target_link_libraries(hpu_seal_bfv_application_image_test
                PRIVATE
                hpu_seal_ckks
        )
        add_test(
                NAME hpu_seal_bfv_application_image_test
                COMMAND hpu_seal_bfv_application_image_test)

        add_executable(hpu_seal_bfv_basic_operation_plan_test
                test/seal_bfv_basic_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_bfv_basic_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_bfv_basic_operation_plan_test
                COMMAND hpu_seal_bfv_basic_operation_plan_test)

        add_executable(hpu_seal_bfv_multiply_operation_plan_test
                test/seal_bfv_multiply_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_bfv_multiply_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_bfv_multiply_operation_plan_test
                COMMAND hpu_seal_bfv_multiply_operation_plan_test)

        add_executable(hpu_seal_bfv_mod_switch_operation_plan_test
                test/seal_bfv_mod_switch_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_bfv_mod_switch_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_bfv_mod_switch_operation_plan_test
                COMMAND hpu_seal_bfv_mod_switch_operation_plan_test)

        add_executable(hpu_seal_bfv_galois_operation_plan_test
                test/seal_bfv_galois_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_bfv_galois_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_bfv_galois_operation_plan_test
                COMMAND hpu_seal_bfv_galois_operation_plan_test)

        add_executable(hpu_seal_ckks_application_image_test
                test/seal_ckks_application_image_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_application_image_test
                PRIVATE
                hpu_seal_ckks
        )
        add_test(
                NAME hpu_seal_ckks_application_image_test
                COMMAND hpu_seal_ckks_application_image_test)

        add_executable(hpu_seal_ckks_metadata_test
                test/seal_ckks_metadata_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_metadata_test
                PRIVATE
                hpu_seal_ckks
        )
        add_test(
                NAME hpu_seal_ckks_metadata_test
                COMMAND hpu_seal_ckks_metadata_test)

        add_executable(hpu_seal_ckks_operation_plan_test
                test/seal_ckks_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_ckks_operation_plan_test
                COMMAND hpu_seal_ckks_operation_plan_test)

        add_executable(hpu_seal_ckks_basic_operation_plan_test
                test/seal_ckks_basic_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_basic_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_ckks_basic_operation_plan_test
                COMMAND hpu_seal_ckks_basic_operation_plan_test)

        add_executable(hpu_seal_ckks_multiply_operation_plan_test
                test/seal_ckks_multiply_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_multiply_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_ckks_multiply_operation_plan_test
                COMMAND hpu_seal_ckks_multiply_operation_plan_test)

        add_executable(hpu_seal_ckks_galois_operation_plan_test
                test/seal_ckks_galois_operation_plan_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_galois_operation_plan_test
                PRIVATE
                hpu_seal_ckks_codegen
        )
        add_test(
                NAME hpu_seal_ckks_galois_operation_plan_test
                COMMAND hpu_seal_ckks_galois_operation_plan_test)

        add_executable(hpu_seal_ckks_software_executor_test
                test/seal_ckks_software_executor_test.cpp
        )
        target_link_libraries(hpu_seal_ckks_software_executor_test
                PRIVATE
                hpu_seal_ckks
        )
        add_test(
                NAME hpu_seal_ckks_software_executor_test
                COMMAND hpu_seal_ckks_software_executor_test)
    endif()

    if(HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE)
    file(SHA256 "${HPU_SEAL_SOURCE_DIR}/CMakeLists.txt" HPU_SEAL_CMAKE_SHA256)
    file(SHA256 "${HPU_SEAL_SOURCE_DIR}/native/src/seal/evaluator.cpp"
        HPU_SEAL_EVALUATOR_SHA256)
    file(SHA256 "${HPU_SEAL_SOURCE_DIR}/native/src/seal/util/rns.cpp"
        HPU_SEAL_RNS_CPP_SHA256)
    file(SHA256 "${HPU_SEAL_SOURCE_DIR}/native/src/seal/util/rns.h"
        HPU_SEAL_RNS_HPP_SHA256)

    add_executable(
        hpu_seal_differential_test
        test/seal_differential_oracle.cpp)
    target_link_libraries(hpu_seal_differential_test PRIVATE SEAL::seal)
    target_link_libraries(
        hpu_seal_differential_test PRIVATE hpu_filesystem_compat)
    target_compile_definitions(hpu_seal_differential_test PRIVATE
        HPU_SEAL_GIT_COMMIT="${HPU_SEAL_GIT_COMMIT}"
        HPU_SEAL_WORKTREE_STATE="${HPU_SEAL_WORKTREE_STATE}"
        HPU_SEAL_CMAKE_SHA256="${HPU_SEAL_CMAKE_SHA256}"
        HPU_SEAL_EVALUATOR_SHA256="${HPU_SEAL_EVALUATOR_SHA256}"
        HPU_SEAL_RNS_CPP_SHA256="${HPU_SEAL_RNS_CPP_SHA256}"
        HPU_SEAL_RNS_HPP_SHA256="${HPU_SEAL_RNS_HPP_SHA256}")
    endif()
endif()

add_subdirectory(test/encode)
add_subdirectory(test/reference)

if(BUILD_TESTING AND HPU_ENABLE_LEGACY_FIXED_PROFILE_TESTS)
    add_test(
            NAME hpu_reference_rejects_noninvertible_plaintext_modulus
            COMMAND hpu_reference_vectors
                    ${CMAKE_CURRENT_BINARY_DIR}/noninvertible_reference_test_data
                    --config ${CMAKE_CURRENT_SOURCE_DIR}/test/config/noninvertible_plaintext_modulus.conf
    )
    set_tests_properties(
            hpu_reference_rejects_noninvertible_plaintext_modulus
            PROPERTIES
            WILL_FAIL TRUE
            TIMEOUT 120
            LABELS "legacy-fixed-profile")
    add_test(
            NAME hpu_reference_rejects_insufficient_bfv_b_range
            COMMAND hpu_reference_vectors
                    ${CMAKE_CURRENT_BINARY_DIR}/insufficient_bfv_b_range_test_data
                    --config ${CMAKE_CURRENT_SOURCE_DIR}/test/config/invalid_bfv_b_range.conf
    )
    set_tests_properties(
            hpu_reference_rejects_insufficient_bfv_b_range
            PROPERTIES
            WILL_FAIL TRUE
            TIMEOUT 120
            LABELS "legacy-fixed-profile")
endif()

# Mathematical fixtures are internal oracle inputs. All target programs use
# the application package pipeline; no direct-ASM delivery target remains.
if(HPU_ENABLE_SEAL_DIFFERENTIAL_ORACLE)
    set(HPU_ORACLE_FIXTURE_ROOT "${CMAKE_CURRENT_BINARY_DIR}/seal_reference_fixture")
    if(BUILD_TESTING)
        add_test(
            NAME hpu_seal_oracle_prepare_reference
            COMMAND hpu_reference_vectors
                    ${HPU_ORACLE_FIXTURE_ROOT}/ciphertext_multiply/test_data
                    ${HPU_ORACLE_FIXTURE_ROOT}
                    --config ${HPU_TEST_CONFIG})
        set_tests_properties(hpu_seal_oracle_prepare_reference PROPERTIES
            FIXTURES_SETUP HPU_SEAL_ORACLE_FIXTURE
            RUN_SERIAL TRUE
            TIMEOUT 300
            LABELS "legacy-fixed-profile")

        add_test(
            NAME hpu_seal_differential_oracle
            COMMAND hpu_seal_differential_test
                    --outputs-root ${HPU_ORACLE_FIXTURE_ROOT}
                    --report-dir ${CMAKE_CURRENT_BINARY_DIR}/seal_oracle)
        set_tests_properties(hpu_seal_differential_oracle PROPERTIES
            FIXTURES_REQUIRED HPU_SEAL_ORACLE_FIXTURE
            RUN_SERIAL TRUE
            TIMEOUT 300
            LABELS "legacy-fixed-profile")

        add_test(
            NAME hpu_seal_oracle_rejects_corrupted_fixture
            COMMAND ${CMAKE_COMMAND}
                    -DORACLE=$<TARGET_FILE:hpu_seal_differential_test>
                    -DSOURCE_OUTPUTS=${HPU_ORACLE_FIXTURE_ROOT}
                    -DWORK_ROOT=${CMAKE_CURRENT_BINARY_DIR}/seal_oracle_corruption
                    -P ${CMAKE_CURRENT_SOURCE_DIR}/test/seal_oracle_corruption_test.cmake)
        set_tests_properties(hpu_seal_oracle_rejects_corrupted_fixture PROPERTIES
            FIXTURES_REQUIRED HPU_SEAL_ORACLE_FIXTURE
            RUN_SERIAL TRUE
            TIMEOUT 300
            LABELS "legacy-fixed-profile")
    endif()
endif()
