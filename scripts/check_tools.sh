#!/bin/sh
# Stop if a tool is missing; warn if its version is not one this was tested with.  usage: check_tools.sh VERILATOR CROSS [make targets]
missing=""
tools="$1 $2gcc $2objcopy g++ python3"
case "$*" in *test*) tools="$tools iverilog" ;; esac
for tool in $tools; do
    command -v "$tool" >/dev/null || missing="$missing $tool"
done
if [ -n "$missing" ]; then
    echo "Missing:$missing" >&2
    echo "On Ubuntu 24.04: sudo apt install make g++ python3 verilator iverilog gcc-riscv64-unknown-elf" >&2
    exit 1
fi
case "$("$1" --version)" in
    "Verilator 5.020 "* | "Verilator 5.024 "*) ;;
    *) echo "note: tested with Verilator 5.020 and 5.024; this is $("$1" --version)" >&2 ;;
esac
case "$(basename "$2") $("$2gcc" -dumpversion)" in
    "riscv64-unknown-elf- 13.2.0" | "riscv-none-elf- 15.2.0") ;;
    *) echo "note: tested with riscv64-unknown-elf-gcc 13.2.0 and riscv-none-elf-gcc 15.2.0; this is $2gcc $("$2gcc" -dumpversion)" >&2 ;;
esac
