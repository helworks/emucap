`0001-vtst-writeback.patch` preserves the arithmetic destination of a USSE VTST
instruction when `test_wben` is set, in addition to its existing predicate.
The result is computed before either destination is stored, including the
subtraction path whose predicate uses an optimized comparison.

The shader cache version changes from 15 to 16 because identical GXP input now
produces different SPIR-V/GLSL. Existing user configuration is unchanged.

`host/apply-usse-hooks.py` applies the patch strictly and idempotently during the
normal adapter build. A partial or incompatible source state fails rather than
silently dropping a hunk. The upstream worktree is an expendable build input;
the patch, hook and tests persist the correction in this adapter.

`tests/test-vtst-writeback.py` compiles the actual translator methods and register
decoder with a numeric builder double. It checks data and predicate destinations,
disabled writeback, selected source components, secondary-program register
mapping, subtraction and existing rejection guards under ASan/UBSan. Native GPU
qualification is recorded separately in rendering-tour evidence.
