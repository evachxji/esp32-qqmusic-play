file(GLOB_RECURSE MAIN_SRCS ./*.cpp ./*.c)
idf_component_register(SRCS ${MAIN_SRCS} INCLUDE_DIRS ".")
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)
