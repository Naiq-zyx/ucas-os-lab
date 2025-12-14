b _start
add-symbol-file build/main
add-symbol-file build/shell
b end_loop
b test/shell.c:main