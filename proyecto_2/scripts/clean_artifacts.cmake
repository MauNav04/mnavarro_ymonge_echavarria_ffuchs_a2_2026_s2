# ============================================================================
# Script CMake de limpieza global de salidas generadas (clean_artifacts)
# Elimina todas las imagenes en images/output/ y todos los CSV en metricas/
# preservando las carpetas y los archivos .gitkeep.
# ============================================================================

if(NOT DEFINED ROOT_DIR)
    set(ROOT_DIR "${CMAKE_CURRENT_LIST_DIR}/..")
endif()

file(GLOB OUT_IMGS
    "${ROOT_DIR}/images/output/*.png"
    "${ROOT_DIR}/images/output/*.ppm"
)
file(GLOB_RECURSE OUT_CSVS
    "${ROOT_DIR}/metricas/*.csv"
    "${ROOT_DIR}/metricas/graficas/*.png"
    "${ROOT_DIR}/metricas/graficas/*.pdf"
    "${ROOT_DIR}/metricas/graficas/*.txt"
)

set(REMOVED_COUNT 0)
foreach(f IN LISTS OUT_IMGS OUT_CSVS)
    file(REMOVE "${f}")
    math(EXPR REMOVED_COUNT "${REMOVED_COUNT} + 1")
endforeach()

message(STATUS "[clean_artifacts] Eliminados ${REMOVED_COUNT} archivos previos en images/output/ y metricas/.")
