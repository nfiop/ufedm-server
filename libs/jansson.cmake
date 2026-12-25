cmake_minimum_required(VERSION 3.20)

# Jansson is already built by ufedmd because it is own dependency
# We just import it from where it is installed to our project as well.

add_library(jansson STATIC IMPORTED GLOBAL)

set_target_properties(jansson PROPERTIES
    IMPORTED_LOCATION
        ${UFEDMD_LIB_JANSSON_INSTALL_DIR}/lib/libjansson.a
)

add_dependencies(jansson jansson_external)
