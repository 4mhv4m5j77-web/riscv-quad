"""Write the Sail 0.12 configuration for this chip from the simulator's defaults."""
import json
import os
import re
import subprocess
import sys

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "sail.json")

# Sail 0.12 needs Zicntr to supply the machine counters mcycle and minstret.
EXTENSIONS = {"M", "A", "Zba", "Zbb", "Zicsr", "Zicntr"}


def zero(bits):
    return {"len": bits, "value": "0x0"}


# The chip has no misaligned memory accesses.
NO_MISALIGNED = {"load_store": {"Some": "AlignmentException"}, "vector": {"Some": "AlignmentException"},
                 "amo": "AlignmentException"}


def region(base, size, ram):
    """A part of the memory map: RAM, or device registers, which have no code and no atomics."""
    return {
        "base": {"len": 64, "value": base}, "size": {"len": 64, "value": size},
        "include_in_device_tree": base == "0x4000_0000",
        "attributes": {
            "mem_type": "MainMemory" if ram else "IOMemory", "cacheable": ram, "coherent": True,
            "executable": ram, "readable": True, "writable": True,
            "read_idempotent": ram, "write_idempotent": ram,
            "misaligned_exceptions": NO_MISALIGNED,
            "atomic_support": "AMOArithmetic" if ram else "AMONone",
            "reservability": "RsrvEventual" if ram else "RsrvNone",
            "supports_cbo_zero": False, "supports_pte_read": False, "supports_pte_write": False}}


TRAPS = """illegal_instruction software_breakpoint hardware_breakpoint load_address_misaligned
    load_access_fault
    load_page_fault samo_address_misaligned samo_access_fault samo_page_fault fetch_address_misaligned
    fetch_access_fault fetch_page_fault software_check reserved_exceptions""".split()

CHANGES = {
    "base": {
        "writable_misa": False,
        "writable_fiom": False,
        "writable_hpm_counters": zero(32),
        "scounteren_writable_bits": zero(32),
        "mcounteren_writable_bits": zero(32),
        "mtvec": {"direct": {"supported": True, "base_alignment": 2},    # one trap handler for everything
                  "vectored": {"supported": False, "base_alignment": 2}},
        "medeleg": {"delegatable_bits": zero(64)},
        "mideleg": {"delegatable_bits": zero("xlen")},
        "xtval_nonzero": {trap: False for trap in TRAPS},                # mtval always reads 0
        "mstatus": {"fs_legal_states": "ExtContext_Off", "vs_legal_states": "ExtContext_Off"}},
    "memory": {
        "pmp": {"count": 0, "usable_count": 0},
        "misaligned": {"exceptions": {**NO_MISALIGNED, "lrsc": "AlignmentException"}},
        "regions": [region("0x0", "0x4000", True), region("0x4000_0000", "0x1000_0000", True),
                    region("0xF000_0000", "0x1000", False)]},
    "platform": {
        "vendorid": 0, "archid": 0, "impid": 0, "hartid": 0,
        "cache_block_size_exp": 4,
        # An lr.w reserves its 16-byte line. The core's own store ends the reservation.
        "reservation": {
            "reservation_set_size_exp": 4, "require_exact_reservation_addr": False,
            "invalidate_on_same_hart_store": True},
        # Machine mode already gives mie bits 3, 7 and 11. The chip uses its own device addresses.
        "clint": {"supported": False, "base": 0, "size": 0},
        "simple_interrupt_generator": {"supported": False, "base": 0},
        "wfi_is_nop": True}}


def extension(name, default):
    if name in EXTENSIONS:
        return {"supported": True}
    if name == "V":
        return {"support_level": "Disabled"}
    if name == "Stateen":
        return {"Smstateen": {"supported": False}, "Ssstateen": {"supported": False}}
    if "supported" not in default:
        sys.exit(f"don't know how to turn off the extension {name}")
    return {"supported": False}


def merge(default, change):
    """Merge named changes into defaults, replacing lists and optional values whole."""
    if not isinstance(default, dict) or not isinstance(change, dict) or set(change) <= {"None", "Some"}:
        return change
    unknown = set(change) - set(default)
    if unknown:
        sys.exit(f"this version of Sail has no setting {unknown}")
    return {k: merge(v, change[k]) if k in change else v for k, v in default.items()}


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: python3 tb/arch/make_sail_config.py SAIL")
    sail = sys.argv[1]
    text = subprocess.check_output([sail, "--rv32", "--print-default-config"], text=True)
    # It is JSON with // comments. Keep strings, drop comments.
    default = json.loads(re.sub(r'("(?:\\.|[^"\\])*")|//[^\n]*', lambda m: m.group(1) or "", text))
    CHANGES["extensions"] = {k: extension(k, v) for k, v in default["extensions"].items()}
    with open(OUT, "w") as f:
        json.dump(merge(default, CHANGES), f, indent=2)
        f.write("\n")
    subprocess.run([sail, "--config", OUT, "--validate-config"], check=True)


if __name__ == "__main__":
    main()
