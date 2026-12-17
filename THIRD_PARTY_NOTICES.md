# Third-Party Notices

This document lists third-party software included in, used by, or referenced by TCMT-M.

TCMT-M itself is licensed under **GNU General Public License v3.0 only (GPL-3.0-only)**. Third-party components remain subject to their respective licenses. Nothing in the project's license changes the licensing terms of third-party components.

## 1. C++ Dependencies

| Component | Source | Version / Revision | License | Usage |
|---|---|---|---|---|
| PDCurses | [PDCurses](https://github.com/dongge0210/PDCurses) | `2ecdeaad328df98380170cfd0f15366aba00e966` | [Public Domain](LICENSES/PDCurses.txt) (core; some demo/X11 files have separate terms) | Terminal UI on Windows |
| ncurses | [ncurses](https://github.com/ThomasDickey/ncurses-snapshots) | `4963a38f4099aa29f2c0d199e4b21c869aa6eecf` | [ncurses license](LICENSES/ncurses.txt) (MIT-style) | Wide-character TUI library on macOS and Linux |
| notcurses | [notcurses](https://github.com/dongge0210/notcurses) | `96416359253d88b6cf0d51fa255bf706594cb136` | [Apache-2.0](LICENSES/Apache-2.0.txt); notice in [notcurses.txt](LICENSES/notcurses.txt) | Experimental TUI backend (`TCMT_TUI_NOTCURSES=ON`) |
| curl | [curl](https://github.com/dongge0210/curl) | `21ee7c381befe202d98c14dd2496f466f923edb4` | [curl License](LICENSES/curl.txt); bundled `ISC.txt` / `BSD-4-Clause-UC.txt` | HTTP client |
| OpenSSL | [OpenSSL](https://github.com/dongge0210/openssl) | `7c9f789fc1d6a95e0f2f6571260fea2c31e9013d` | [Apache-2.0](LICENSES/Apache-2.0.txt) | TLS backend |
| SQLite | [SQLite](https://github.com/dongge0210/sqlite) | `b7defd99b3b4438b250ee9489036f1048e698ef9` | [Public Domain](LICENSES/SQLite.txt) | Database |
| nlohmann/json | [nlohmann/json](https://github.com/dongge0210/json) | `2312eacfb1b8e5baccd4d45145e0f22c1c177980` | [MIT](LICENSES/nlohmann-json.txt) | JSON processing |
| zstd | [zstd](https://github.com/dongge0210/zstd) | `f8ebfae68b2658320d7be249a695ad8795afacbd` | [BSD-3-Clause](LICENSES/BSD-3-Clause.txt) | Compression component |
| libpsl | [libpsl](https://github.com/dongge0210/libpsl) | `491a7a7d44098ea5b4c7f5d982c7c06f67d92123` | [MIT](LICENSES/libpsl.txt) | Public Suffix List |
| tpm2-tss | [tpm2-tss](https://github.com/dongge0210/tpm2-tss) | `75356843c846e51013b11827998efe416026af8a` | [BSD-2-Clause](LICENSES/BSD-2-Clause.txt) | TPM support |
| USBMonitor-cpp | [USBMonitor-cpp](https://github.com/dongge0210/USBMonitor-cpp) | `63b5389b00ed25547382054fe996d44b26f38e7f` | [MIT](LICENSES/USBMonitor-cpp.txt) | USB monitoring |

## 2. Reference-only Components

| Component | Source | Revision | License Status | Usage |
|---|---|---|---|---|
| libusb_scsi_command | [libusb_scsi_command](https://github.com/dongge0210/libusb_scsi_command) | `70f50525b72766bc4641c758b5f2adc0698a95e4` | No license file in the repository; not verified | Reference code only; not built or linked into TCMT-M |

Reference-only components are not considered part of the application's build or runtime dependencies. Their original licensing terms still apply independently.

## 3. .NET Dependencies

The Avalonia frontend uses NuGet packages. The following direct dependencies have been identified:

| Component | Package | Version | License |
|---|---|---|---|
| Avalonia | Avalonia | 12.2.2 | MIT |
| CommunityToolkit.Mvvm | CommunityToolkit.Mvvm | 8.4.2 | MIT |
| Serilog | Serilog | 4.4.2 | Apache-2.0 |
| Serilog.Sinks.File | Serilog.Sinks.File | 8.0.0 | Apache-2.0 |

Other direct and transitive NuGet dependencies, platform-specific runtime assets, and bundled resources must be verified before a release.

## 4. License and Copyright Notices

Third-party components retain their original copyright notices and license terms.

Where required, the corresponding license texts and notices must be included with distributed copies of the software.

Full license texts are kept in `LICENSES/` and installed alongside the binary by the CMake install rule. They are copied verbatim from the pinned submodule revisions; update them together with a submodule bump.

- `LICENSES/Apache-2.0.txt` — OpenSSL and notcurses
- `LICENSES/BSD-2-Clause.txt` — tpm2-tss
- `LICENSES/BSD-3-Clause.txt` — zstd
- `LICENSES/curl.txt` — curl; `LICENSES/ISC.txt` and `LICENSES/BSD-4-Clause-UC.txt` are the additional texts bundled in curl's `LICENSES/`
- `LICENSES/PDCurses.txt` — PDCurses public-domain statement
- `LICENSES/SQLite.txt` — SQLite public-domain notice
- `LICENSES/ncurses.txt` — ncurses
- `LICENSES/notcurses.txt` — notcurses `COPYRIGHT` notice (Apache-2.0; also records the MIT notice for `src/fetch/ncart.c`)
- `LICENSES/nlohmann-json.txt` — nlohmann/json
- `LICENSES/libpsl.txt` — libpsl
- `LICENSES/USBMonitor-cpp.txt` — USBMonitor-cpp

`libusb_scsi_command` has no license text because the repository contains no license file; it is reference-only and not distributed in build products.

Apache-2.0 components may also contain upstream NOTICE files or attribution requirements. These must be reviewed and preserved where applicable.

## 5. Scope and Maintenance

This document is maintained as a dependency attribution record, not as a replacement for the original license texts.

Dependency versions and revisions should be updated whenever the corresponding dependency is upgraded or replaced.

The release package should include the applicable third-party license texts and notices.

Last reviewed: 2026-12-17
