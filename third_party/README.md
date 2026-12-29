# Third-party sources

- `scs_sdk/include/`: official SCS Telemetry & Input SDK 1.16, downloaded from the [official SCS archive](https://download.eurotrucksimulator2.com/scs_sdk_1_16.zip) on 2026-11-04. [Official documentation/download page](https://modding.scssoft.com/wiki/Documentation/Engine/SDK/Telemetry). License: `licenses/SCS-SDK.txt`.
- `licenses/Deppelover-MIT.txt`: car_automatic_transmission, inspected at commit `254a2f6aba56b7e41b879143daec7ff40f3bac4f`. Source: https://github.com/deppelover/car_automatic_transmission . Reference for call-site hooks; the upstream DLL is not included.
- `licenses/DazDrive-MIT.txt`: DazDrive, inspected as an engineering reference. Source: https://github.com/DamienDutch/dazdrive . The upstream DLL and source checkout are not included.
- `licenses/MinGW-w64-runtime.txt`: runtime notices supplied with the pinned w64devkit toolchain; retained for the statically linked runtime portions.
- `licenses/GPL-3.0.txt` and `licenses/GCC-Runtime-Exception.txt`: GCC runtime/header terms (GPLv3 with Runtime Library Exception 3.1), from the [GCC source tree](https://github.com/gcc-mirror/gcc). See the [official runtime license explanation](https://gcc.gnu.org/onlinedocs/libstdc++/manual/license.html). These notices do not designate the project's own code as GPL.

Version 0.6.0 builds against the [SCS SDK 1.17](../viper_t56_dx11/sdk/scs/) and [ReShade API 21](../viper_t56_dx11/sdk/reshade/) headers. The older SDK 1.16 above is retained for reference. The full ZIP includes the unchanged x64 runtime from [ReShade 6.9.1 Full Add-On](https://reshade.me/downloads/ReShade_Setup_6.9.1_Addon.exe) as dxgi.dll under the [ReShade license](../viper_t56_dx11/sdk/reshade/LICENSE.md).

The compiler (w64devkit 2.11.0) is a local dependency excluded from Git. Game binaries, DLC archives, extracted engine definitions and disassembly are excluded. Native tests map the locally supplied executable as a resource without starting the game.

Distribution ZIPs retain the notices in `README.txt`. The third-party licenses apply to their respective material and do not by themselves license the whole project.
