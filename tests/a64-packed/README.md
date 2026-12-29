# Packed byte extraction on AArch64

[Regression test](probe.c) · [Benchmark](bench.c) · [Native macOS driver](run.py)

An unsigned word table often encodes four bytes per entry. Given an unsigned index `i` and an ordinary `const unsigned *p`, consider

```c
return (p[i >> 2] >> ((i & 3) << 3)) & 255u;
```

On a little-endian AArch64 target the word starts at byte offset `i & ~3` and the selected lane adds `i & 3`. Their sum is `i`. The [late IR pass](../../src/ir/prepare_codegen.cpp) verifies that both operands use the same SSA index and that the load, shift and address have no other users. For 32-bit indices it also checks the intermediate extension and scaling before changing them. The narrower load stays at the original read, loses word-specific alias metadata and requires only byte alignment. This preserves a read that precedes a possibly aliasing store.

On Apple silicon, FTLC 0.5.5 emits five instructions before return for the 32-bit probe. The patch reduces this to one indexed byte load. Stock 0.5.5 combines the lane mask and left shift into `ubfiz`. The 64-bit index uses `ldrb w0, [x0, x1]`.

```asm
// Before, 32-bit unsigned index
lsr  w9, w1, #2
ldr  w9, [x0, w9, uxtw #2]
ubfiz w10, w1, #3, #2
lsr  w9, w9, w10
and  w0, w9, #255
ret

// After
ldrb w0, [x0, w1, uxtw]
ret
```

## How to reproduce

Use stock FTLC 0.5.5 at `04df8fc49ed89a7cdd3d308a9ba25953f9fbec10` and the patched tree. Both measured compilers were built natively on macOS, starting from the same unmodified FTLC 0.4.28 native compiler. No trained runtime cache was included. See [building for other targets](../../docs/build.md#other-targets) for the target configuration.

Run the following Bash commands in each source tree with `BOOT` set to the absolute path of the bootstrap compiler and `OUT` set to a separate absolute build directory per tree. Build `mkembed` separately in each tree.

```bash
export FTLC_NOCACHE=1
gen="$OUT/gen"
mkdir -p "$gen" "$OUT"/{1,2,3}
flags=(-std=c++23 -O3 -w -DFTL_ARCH_A64 -DFTL_OS_MACOS -Isrc -I"$gen")
"$BOOT" -std=c++23 -O3 src/tools/mkembed.cpp -o "$OUT/mkembed"
"$OUT/mkembed" src "$gen" a64-macos
"$BOOT" "${flags[@]}" src/tools/mkimage.cpp -o "$OUT/mkimage"
"$OUT/mkimage" "$gen/libimage.bin" "$gen/libimage_embed.cpp"
compiler="$BOOT"
for stage in 1 2 3; do
    "$compiler" "${flags[@]}" src/unity.cpp -o "$OUT/$stage/ftlc"
    compiler="$OUT/$stage/ftlc"
done
cmp "$OUT/2/ftlc" "$OUT/3/ftlc"
```

Stages 2 and 3 matched byte for byte in each tree. Use the same output basename across stages because the Mach-O signature includes it.

Run from the modified tree on Apple silicon with Python 3 and the macOS command line tools. Set `ORIGINAL` and `PATCHED` to the two stage 3 compiler paths.

```sh
python3 tests/a64-packed/run.py "$ORIGINAL" "$PATCHED" measurements.json --rounds 30
FTLC_NOCACHE=1 "$PATCHED" -O3 tests/a64-packed/probe.c -o probe
./probe
otool -tvV probe
```

The driver verifies the IR at both optimization levels. The executable checks all 4,096 byte positions for 32-bit and 64-bit indices and an intervening store through an alias. Negative cases cover volatile and atomic reads, another use of the word or shift, different indices and an incorrect shift scale. Both compilers passed the executable probe with IR verification enabled at `-O0` through `-O3` on native macOS and in an AArch64 Linux container.

## FTLC 0.5.5 measurements

On an Apple M4 Max running macOS 27.2.1, the patched compiler reduced median elapsed time for packed gathers by **46.3% at `-O2` and 44.0% at `-O3`**. The gather improved in 29 of 30 pairs at `-O2` and all 30 pairs at `-O3`. Dependent reads took 19.3% and 11.4% less time. The benchmark executable’s Mach-O `__text` shrank from 4,416 to 4,336 bytes at both levels.

### Elapsed time

Median milliseconds per batch, lower is better. The [driver](run.py) disables FTLC’s build cache, warms up twice and alternates the order of the two compilers over 30 measured rounds per optimization level. Compilation includes process startup and linking. Runtime timings use the monotonic clock inside the executable.

| Batch | Stock -O2 | Patched -O2 | Stock -O3 | Patched -O3 |
|---|---:|---:|---:|---:|
| Packed gather | 95.104 | 51.031 | 83.802 | 46.911 |
| Dependent reads | 110.374 | 89.020 | 108.343 | 96.031 |
| Direct byte control | 49.309 | 51.895 | 46.142 | 50.128 |
| Compile and link | 28.983 | 28.989 | 27.196 | 33.579 |

At `-O3`, the middle 50% of gather times spanned 77.990–113.299 ms before and 40.083–54.304 ms after. The host was running other workloads. The direct byte control took 8.6% longer despite identical optimized IR. Median compile and link time rose 23.5% even though the patched compiler won 16 of 30 timing pairs. Both comparisons had overlapping interquartile ranges. Absolute times should only be compared within this session.

The gather and control each make 4,096 passes over a deterministic index array, alternating lengths of 16,384 and 16,383. The dependent chain makes 1,024 passes of 16,384 lookups. The table occupies 16 KiB. The JSON contains all elapsed times, checksums, source and compiler hashes, IR byte-load counts and text sizes.

### Supplementary fixed-block gzip test

The same stage 3 compilers built the IR960 fixed-Huffman codec for four 4 KiB inputs (repeated text, source, compiler binary and noise). Each batch made 2,048 calls. These medians cover 20 alternating rounds after two warm-ups. All inputs round-tripped and matched the reference compressed lengths and CRCs.

| Batch | Stock -O2 | Patched -O2 | Stock -O3 | Patched -O3 |
|---|---:|---:|---:|---:|
| Encode | 141.220 | 116.722 | 133.335 | 121.982 |
| Decode | 126.642 | 124.835 | 131.777 | 140.442 |

At `-O3` encoding took 8.5% less elapsed time and decoding took 6.6% more. The patched build won 12 of 20 encode pairs and 8 of 20 decode pairs. The standalone benchmark and regression test do not depend on IR960.

### Process CPU time

To check sensitivity to scheduling, repeat each series with only `CLOCK_MONOTONIC` replaced by `CLOCK_PROCESS_CPUTIME_ID` in a temporary copy of the C benchmark. The table reports median CPU milliseconds per batch. These are separate runs with the same compiler binaries, workloads and round counts. All checksums matched the elapsed-time runs.

| Batch | Stock -O2 | Patched -O2 | Stock -O3 | Patched -O3 |
|---|---:|---:|---:|---:|
| Packed gather | 87.847 | 45.024 | 94.576 | 49.328 |
| Dependent reads | 108.341 | 89.749 | 116.785 | 108.317 |
| Direct byte control | 43.685 | 45.242 | 46.583 | 56.782 |
| Encode | 125.656 | 111.347 | 111.552 | 108.780 |
| Decode | 138.742 | 118.156 | 122.491 | 109.332 |

At `-O3` the changes in CPU time were -47.8% for packed gathers, -7.3% for dependent reads, -2.5% for encoding and -10.7% for decoding. The gather won all 30 CPU-time pairs, but the control varied by +21.9% and the direction of the decode result changed between series. Only the gather showed a large, consistent improvement across both timers. These measurements cover one machine and small inputs. They do not establish an application-wide speedup.
