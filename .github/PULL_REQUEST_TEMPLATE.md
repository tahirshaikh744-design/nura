## Summary
Describe the change and why it is needed.

## Checklist
- [ ] Pure C99 compiler changes use only the 7 permitted headers (`ctype.h`, `stdarg.h`, `stdbool.h`, `stdint.h`, `stdio.h`, `stdlib.h`, `string.h`)
- [ ] Zero compiler warnings under strict C99 / MSVC `/W4 /WX`
- [ ] All shell/PowerShell/Makefile/YAML paths are double-quoted
- [ ] All modified `.nura` files pass `nurac fmt --check`
- [ ] All test suites pass (`build.ps1 -Test` / `sh build.sh --test`)
- [ ] `docs/spec.md` and `README.md` updated if CLI or language behavior changed
