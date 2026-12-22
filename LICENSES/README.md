# ArcticC OS licensing

Copyright (c) 2020–2026 Žan Luka Artič.

The original ArcticC OS source code in this repository is licensed under the GNU General Public License, version 2 only (`GPL-2.0-only`), as set out in [LICENSE](../LICENSE). This includes the operating-system implementation, built-in applications, graphical resources, build scripts and tests, except where a file has its own license or is expressly identified below.

## Independent applications and development interfaces

As an additional permission for ArcticC OS code whose copyright is held by its licensors, an independent application that uses the operating system solely through its public system-call, documented application, or package interfaces may be developed and distributed under a license chosen by the author of that application. The additional permission applies to the application's interface use and does not change the GPL obligations for distribution of the operating system itself, modifications to its GPL-covered code, or works incorporating other GPL-covered implementation code.

Application runtime libraries, standard libraries and SDK interfaces that carry the MIT license may be combined with independent applications under those MIT terms, including proprietary applications. The retained [MIT license](MIT.txt) applies to the components expressly identified as MIT in their own licensing notices and in the pinned ArcticC toolchain's license inventory.

## Third-party works and the pinned toolchain

The `toolchain/ArcticC` submodule maintains its own licensing inventory, including distinct terms for application-facing runtimes and SDK, the Slovenian word table (CC BY-SA 4.0), the bundled font (SIL OFL 1.1), cryptographic and image-processing components, certificate data and any firmware resources. Retain the submodule's notices and licenses when redistributing its components.

As an additional permission for original ArcticC OS code, the copyright holder permits that code to be combined and distributed in a system image containing the separately licensed Slovenian word-table data, font data, certificate data and firmware resources identified by the pinned toolchain's third-party notices. Their original terms remain applicable, and the GPL terms remain applicable to the covered operating-system code. This permission does not change the license of any third-party component or waive applicable obligations for its distribution.

The vendored FatFs implementation at [scripts/third-party/fatfs](../scripts/third-party/fatfs/README.md) retains ChaN's original permissive license in the upstream source files.

External bootloaders, firmware and build/test tools retain their own licenses. When distributing bootable media together with Limine, include the copyright, license and third-party texts supplied in the corresponding Limine release. OVMF and QEMU are external test dependencies and are not part of the standard ArcticC OS kernel release.

The license changes for future distributions do not remove permissions already granted for versions released under the MIT license. This policy applies to source redistributions by the ArcticC OS project and should be accompanied by the complete corresponding source of GPL-covered binaries, including the exact pinned toolchain and the scripts needed to build and install them.
