if(EXISTS "${SRC}")
    execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SRC}" "${DST}"
        COMMAND_ERROR_IS_FATAL ANY)
else()
    message(WARNING "Missing ${SRC}. Build the OCaml engine with dune build @all before bundling.")
endif()
