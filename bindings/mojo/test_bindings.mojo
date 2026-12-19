# MA7-S1 - consumer proof for the MimirAlloc Mojo bindings module.
#
# This program imports the bindings module (bindings/mojo/mimir_alloc.mojo)
# and exercises the allocator THROUGH THE MODULE - it contains no raw
# external_call of its own:
#
#   mimir_malloc   - allocate block 1, write a known pattern,
#                    read it back byte for byte
#   mimir_calloc   - allocate block 2, verify every byte is zero
#   mimir_realloc  - grow block 1, verify the original bytes are
#                    preserved across the grow and the tail is writable
#   mimir_free     - release both blocks
#
# Exit behaviour mirrors tests/mojo/test_f003.mojo: one PASS/FAIL
# line per step; on any failure it raises after cleanup, so the
# process exits non-zero. On full success it prints
# "TEST_BINDINGS RESULT: PASS" and returns normally (exit 0).

from mimir_alloc import mimir_malloc, mimir_calloc, mimir_realloc, mimir_free


def pattern_byte(i: Int) -> UInt8:
    return UInt8((i * 3 + 17) % 256)


def main() raises:
    var failures = 0

    # Step 1: mimir_malloc(64) + known pattern write/readback.
    var p1 = mimir_malloc(64)
    if Int(p1) == 0:
        print("STEP1 mimir_malloc(64): FAIL (null return)")
        raise Error("TEST_BINDINGS: mimir_malloc returned null")
    for i in range(64):
        p1[unsafe_offset=i] = pattern_byte(i)
    var ok1 = True
    for i in range(64):
        if p1[unsafe_offset=i] != pattern_byte(i):
            ok1 = False
    if ok1:
        print("STEP1 mimir_malloc(64) + pattern write/readback: PASS")
    else:
        print("STEP1 mimir_malloc(64) + pattern write/readback: FAIL")
        failures += 1

    # Step 2: mimir_calloc(16, 4) = 64 bytes, must arrive zeroed.
    var p2 = mimir_calloc(16, 4)
    if Int(p2) == 0:
        print("STEP2 mimir_calloc(16, 4): FAIL (null return)")
        mimir_free(p1)
        raise Error("TEST_BINDINGS: mimir_calloc returned null")
    var ok2 = True
    for i in range(64):
        if p2[unsafe_offset=i] != UInt8(0):
            ok2 = False
    if ok2:
        print("STEP2 mimir_calloc(16, 4) arrives zeroed (64 bytes): PASS")
    else:
        print("STEP2 mimir_calloc(16, 4) arrives zeroed (64 bytes): FAIL")
        failures += 1

    # Step 3: mimir_realloc(p1, 256); first 64 bytes preserved.
    var live = mimir_realloc(p1, 256)
    if Int(live) == 0:
        print("STEP3 mimir_realloc(p1, 256): FAIL (null return)")
        failures += 1
        live = p1
    else:
        var ok3 = True
        for i in range(64):
            if live[unsafe_offset=i] != pattern_byte(i):
                ok3 = False
        for i in range(64, 256):
            live[unsafe_offset=i] = pattern_byte(i)
        for i in range(64, 256):
            if live[unsafe_offset=i] != pattern_byte(i):
                ok3 = False
        if ok3:
            print(
                "STEP3 mimir_realloc grow 64 -> 256, contents"
                " preserved + tail writable: PASS"
            )
        else:
            print(
                "STEP3 mimir_realloc grow 64 -> 256, contents"
                " preserved + tail writable: FAIL"
            )
            failures += 1

    # Step 4: mimir_free both blocks.
    mimir_free(live)
    mimir_free(p2)
    print("STEP4 mimir_free(realloc block) + mimir_free(calloc block): PASS")

    if failures == 0:
        print("TEST_BINDINGS RESULT: PASS")
    else:
        print("TEST_BINDINGS RESULT: FAIL")
        raise Error("TEST_BINDINGS: one or more steps failed")
