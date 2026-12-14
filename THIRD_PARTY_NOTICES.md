# Third-Party Notices

This document lists third-party software included in, used by, or referenced by TCMT-M.

TCMT-M itself is licensed under **GNU General Public License v3.0 only (GPL-3.0-only)**. Third-party components remain subject to their respective licenses. Nothing in the project's license changes the licensing terms of third-party components.

## 1. C++ Dependencies

| Component | Source | Version / Revision | License | Usage |
|---|---|---|---|---|
| PDCurses | [PDCurses](https://github.com/dongge0210/PDCurses) | Pinned submodule revision | Public Domain (core; some files may have separate terms) | Terminal UI on Windows |
| curl | [curl](https://github.com/dongge0210/curl) | `21ee7c381befe202d98c14dd2496f466f923edb4` | curl License | HTTP client |
| OpenSSL | [OpenSSL](https://github.com/dongge0210/openssl) | `7c9f789fc1d6a95e0f2f6571260fea2c31e9013d` | Apache-2.0 | TLS backend |
| SQLite | [SQLite](https://github.com/dongge0210/sqlite) | `b7defd99b3b4438b250ee9489036f1048e698ef9` | Public Domain | Database |
| nlohmann/json | [nlohmann/json](https://github.com/dongge0210/json) | `2312eacfb1b8e5baccd4d45145e0f22c1c177980` | MIT | JSON processing |
| zstd | [zstd](https://github.com/dongge0210/zstd) | `f8ebfae68b2658320d7be249a695ad8795afacbd` | BSD-3-Clause | Compression component |
| libpsl | [libpsl](https://github.com/dongge0210/libpsl) | `491a7a7d44098ea5b4c7f5d982c7c06f67d92123` | MIT | Public Suffix List |
| tpm2-tss | [tpm2-tss](https://github.com/dongge0210/tpm2-tss) | `75356843c846e51013b11827998efe416026af8a` | BSD-2-Clause | TPM support |
| USBMonitor-cpp | [USBMonitor-cpp](https://github.com/dongge0210/USBMonitor-cpp) | `63b5389b00ed25547382054fe996d44b26f38e7f` | MIT | USB monitoring |

## 2. Reference-only Components

| Component | Source | Revision | License Status | Usage |
|---|---|---|---|---|
| libusb_scsi_command | [libusb_scsi_command](https://github.com/dongge0210/libusb_scsi_command) | `70f50525b72766bc4641c758b5f2adc0698a95e4` | Not yet verified | Reference code only; not built or linked into TCMT-M |

Reference-only components are not considered part of the application's build or runtime dependencies. Their original licensing terms still apply independently.

## 3. .NET Dependencies

The Avalonia frontend uses NuGet packages. The following direct dependencies have been identified:

| Component | Package | Version | License |
|---|---|---|---|
| Avalonia | Avalonia | 12.2.1 | MIT |
| CommunityToolkit.Mvvm | CommunityToolkit.Mvvm | 8.4.2 | MIT |
| Serilog | Serilog | 4.4.2 | Apache-2.0 |
| Serilog.Sinks.File | Serilog.Sinks.File | 7.0.0 | Apache-2.0 |

Other direct and transitive NuGet dependencies, platform-specific runtime assets, and bundled resources must be verified before a release.

## 4. License and Copyright Notices

Third-party components retain their original copyright notices and license terms.

Where required, the corresponding license texts and notices must be included with distributed copies of the software.

Apache-2.0 components may also contain upstream NOTICE files or attribution requirements. These must be reviewed and preserved where applicable.

## 5. Scope and Maintenance

This document is maintained as a dependency attribution record, not as a replacement for the original license texts.

Dependency versions and revisions should be updated whenever the corresponding dependency is upgraded or replaced.

The release package should include the applicable third-party license texts and notices.

Last reviewed: 2026-12-11
