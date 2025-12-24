b _start
add-symbol-file build/main
add-symbol-file build/shell
add-symbol-file build/recv
add-symbol-file build/recv2
b end_loop
b test/shell.c:main