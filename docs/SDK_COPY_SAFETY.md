# SDK v0.50 process-copy bounds

This is a host-side audit of the SDK code already linked into the 0.1.1 radio ELF.
It is not evidence that any particular console crash had this cause.

The actual `fruityfish.elf` disassembly of `kernel_proc_copyin` stores the original
transfer length in `rbx` and its completed offset in `r14`. Each fallback iteration
fetches the current physical page's remaining bytes, then performs:

```asm
mov page_left, r15
cmp rbx, r15
cmovae rbx, r15
; copy r15 bytes from local_buffer + r14
add r15, r14
cmp rbx, r14
jb next_page
```

The final iteration uses `min(page_left, original_length)`, although it needs
`min(page_left, original_length - completed_offset)`. The analogous copy-out loop
has the same defect. The first `mdbg_copyin/out` attempt can succeed and bypass the
fallback; that does not make callers safe when the fallback is used.

FruityFish calls these functions for PCM ring chunks, stream-player pool reads,
and texture reads/writes. Several transfers cross page boundaries. The mutex in
the original `src/radio/kwrap.c` serialized calls but did not bound their sizes.

The wrappers now split every transfer at **both** addresses' 4 KiB boundaries and
call the real SDK function separately for each piece. Each real process-copy call
then needs at most one fallback-page iteration. Both process-copy directions and
the underlying kernel-copy primitives use the same bounds. The recursive mutex
stays held across the whole original transfer. A nonzero SDK result stops the
transfer immediately and is returned unchanged; zero length is a no-op. Null and
overflowing nonempty ranges are rejected before any SDK call.

No game addresses or offsets changed. The existing workaround and SDK-fallback
analysis in ScriptHook VI's GPL PS5 `payload/target.c` independently corroborate
the defect. The FruityFish fix adds local-address bounds and range validation.

`tests/kwrap_copy_test.c` compiles the production wrappers with guarded memcpy
mocks. It verifies exact tail sizes and adjacent canaries, aligned and differently
unaligned source/destination pages, 30,720-byte ring transfers, 64 KiB images,
3 MiB pool reads, zero/invalid/overflow ranges, partial failure, recursive fallback
and complete-transfer serialization between two threads. It performs no console
operations.
