# Contributing to RoomGuard

Thank you for helping make pocket privacy protection simpler, more honest, and accessible to everyone!

## Strict Rules Before Opening a PR

1. **100% passive listen-only**: PRs that add deauthentication, disassociation, jamming, packet injection, active probing of private devices, rogue AP spoofing, or credential capture will be closed immediately.
2. **Never submit real PII**: Do **not** commit real neighbor MAC addresses, real SSIDs, hotel names, or `.pcap` captures. All test vectors in `tests/` must use synthetic locally administered RFC addresses (`02:00:00:...`).
3. **Keep firmware binaries out of Git**: Compiled `.bin`/`.elf` files belong in GitHub Releases, never in repository commits.

## Fast 5-Minute Ways to Contribute

### 1. Add a Camera / IoT OUI Prefix or Hotspot Keyword
- Edit `kOuiTable` or `kCameraKeywords` in [`lib/rg_core/rg_core.cpp`](lib/rg_core/rg_core.cpp).
- Add a synthetic test case in [`tests/test_rg_core.cpp`](tests/test_rg_core.cpp).
- Mention the public IEEE OUI registry reference or product family in your PR description.

### 2. Add a New ESP32 Board Mapping
- Add a new `[env:<board>]` section to [`platformio.ini`](platformio.ini) with `RG_LED_GPIO`, `RG_BTN_GPIO`, `RG_HAS_5GHZ`, and `RG_BOARD_NAME`.
- Note whether the board was physically bench-tested (flash offset, USB chip, RGB color order).

### 3. Improve Dashboard Translations or Physical Inspection Tips
- Edit `I18N` in [`web/index.html`](web/index.html) and verify syntax with `node --check`.
- Keep all UI dependencies zero-CDN and offline-friendly (so the upcoming SoftAP phone portal works without internet).

## Local Checks (Run Before Pushing)

```bash
# Pure C++17 detection engine unit tests (< 1s)
clang++ -std=c++17 -Wall -Wextra -Werror \
  -Ilib/rg_core lib/rg_core/rg_core.cpp tests/test_rg_core.cpp \
  -o /tmp/test_rg_core && /tmp/test_rg_core

# Check web/index.html inline JavaScript syntax
python3 -c 'import re,pathlib; m=re.search(r"<script>(.*)</script>",pathlib.Path("web/index.html").read_text(),re.S); pathlib.Path("/tmp/rg_check.js").write_text(m.group(1))' \
  && node --check /tmp/rg_check.js && rm -f /tmp/rg_check.js
```
