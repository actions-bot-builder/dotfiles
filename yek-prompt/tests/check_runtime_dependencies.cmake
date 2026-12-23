execute_process(
    COMMAND "${READELF}" -d "${APP}"
    RESULT_VARIABLE result
    OUTPUT_VARIABLE dynamic_section
    ERROR_VARIABLE error_output)
if(NOT result EQUAL 0)
    message(FATAL_ERROR "readelf failed for ${APP}: ${error_output}")
endif()

foreach(unwanted IN ITEMS "libmpv" "libluajit" "libtag")
    if(dynamic_section MATCHES "${unwanted}")
        message(FATAL_ERROR "${APP} unexpectedly depends on ${unwanted}")
    endif()
endforeach()
