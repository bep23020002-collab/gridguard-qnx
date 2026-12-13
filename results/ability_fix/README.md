# Re-run after the procmgr_ability fix (2026-12-14, QNX 8.0 VM)

`procmgr_ability()` now denies and locks both domains in the single
`PROCMGR_AID_EOL` entry (commit 3e8cdbe). Everything was rebuilt and re-run:

| log | result |
|---|---|
| `make_ability.log` | build: 0 warnings, 0 errors |
| `ai_guard_ability.log` | `scripts/test_ai_guard.sh`: 13 passed, 0 failed |
| `tripout_ability.log` | `scripts/test_tripout.sh`: 5 passed, 0 failed |
| `codelab_P20.log` | codelab programs on the `-P 20` image: untrusted PASS (max 19), pulseloop 50 (fixed-priority channel), `-n` clamped to 19 |
| `codelab_default.log` | codelab programs on a default image (no `-P`): untrusted reaches 63 (FAIL, as the codelab explains), pulseloop and `-n` both keep 50 |
