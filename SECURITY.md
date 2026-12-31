# Security Policy

## Supported Versions

| Version | Supported |
| :--- | :--- |
| `0.1.0-alpha` | Yes |

## Reporting a Vulnerability

If you discover a security vulnerability in the `nurac` compiler, generated C99 runtime, or standard library (`std/`):

1. **Do not open a public GitHub issue** with exploit details before maintainers have had a chance to investigate and prepare a fix.
2. Report the issue privately via GitHub Security Advisories (**Security -> Advisories -> Report a vulnerability**) on this repository.
3. Include as much detail as possible:
   - Nura version (`nurac --version`), OS, and host C compiler (`clang`/`gcc`/`cl.exe`)
   - Minimal `.nura` reproducer or CLI command
   - Expected behavior vs. observed behavior (e.g., crash, out-of-bounds read/write, escape-analysis bypass, or path-resolution issue)

Maintainers will acknowledge reports promptly, evaluate severity and affected components, and coordinate a fix and release advisory.
