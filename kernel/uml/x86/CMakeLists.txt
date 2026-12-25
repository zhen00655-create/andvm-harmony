cmake_minimum_required(VERSION 3.22)
project(harmosail_x86_engine LANGUAGES C CXX ASM)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(ARCHITECTURE_arm64 ON)
set(HAS_CLANG_PRESERVE_ALL OFF)

set(HARMOSAIL_X86_SOURCE "" CACHE PATH "Prepared Kernarium and arithmetic sources")
set(darwin "${HARMOSAIL_X86_SOURCE}/darwin")
set(cpu "${darwin}/cpu/x86_64")
set(engine "${cpu}/gadgets")
set(unit "${HARMOSAIL_X86_SOURCE}/tests/unit")
add_subdirectory("${HARMOSAIL_X86_SOURCE}/math/External/SoftFloat-3e" softfloat)
add_subdirectory("${HARMOSAIL_X86_SOURCE}/math/External/cephes" cephes)

set(generator "${engine}/engine/generate_baked.py")
set(scalar "${CMAKE_CURRENT_BINARY_DIR}/baked_scalar.inc")
set(tail "${CMAKE_CURRENT_BINARY_DIR}/baked_tail.inc")
add_custom_command(OUTPUT "${scalar}" "${tail}"
    COMMAND "${Python3_EXECUTABLE}" -B "${generator}" --output "${scalar}" --tail-output "${tail}"
    DEPENDS "${generator}" VERBATIM)
set_source_files_properties("${engine}/engine.S" PROPERTIES OBJECT_DEPENDS "${scalar};${tail}")

add_library(harmosail_x86_engine STATIC
    guest_memory.cpp
    "${darwin}/memory/domain_heap.cpp"
    "${cpu}/cpu_state.cpp" "${cpu}/decoder.cpp" "${cpu}/code_page_registry.cpp"
    "${cpu}/fp_model.cpp" "${cpu}/segments.cpp" "${cpu}/split_operand_lock.cpp"
    "${engine}/engine.S" "${engine}/exception_checks.cpp" "${engine}/executor.cpp"
    "${engine}/native_builder.cpp" "${engine}/native_memory.cpp" "${engine}/program.cpp"
    "${engine}/translation_space.cpp" "${engine}/x87_math.cpp")
target_include_directories(harmosail_x86_engine PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${darwin}" "${darwin}/include"
    PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_definitions(harmosail_x86_engine PUBLIC DARWIN_UML_GUEST_PAGE_SIZE=4096
    DARWIN_UML_X86_64_GUEST=1 UML_GADGET_CACHE_CENSUS=0 UML_GADGET_CACHE_SLOTS=65536
    UML_GADGET_RESIDENT_GENERATIONS=4)
target_compile_options(harmosail_x86_engine PRIVATE -ffixed-x18)
target_link_libraries(harmosail_x86_engine PUBLIC cephes_128bit softfloat_3e Threads::Threads)

enable_testing()
add_executable(x86-body "${unit}/x86_64/x86_64_gadget_body_tests.cpp")
target_include_directories(x86-body PRIVATE "${unit}/require")
target_link_libraries(x86-body PRIVATE harmosail_x86_engine)
add_test(NAME x86-body COMMAND x86-body)

add_executable(x86-abi-smoke "${CMAKE_CURRENT_SOURCE_DIR}/../../../tests/uml/x86-abi.cpp")
target_include_directories(x86-abi-smoke PRIVATE "${unit}/require" "${unit}/x86_64")
target_link_libraries(x86-abi-smoke PRIVATE harmosail_x86_engine)
add_test(NAME x86-abi-smoke COMMAND x86-abi-smoke)
