# NimbusGamepadUm — Nimbuzz virtual game pad (UMDF 2 HID minidriver)

A NimbusPlay-owned virtual **generic HID game pad**. It presents one game pad to
Windows per player slot so that games running in a session see a normal HID
controller, and the host stream service publishes controller state into it.

This is a pure UMDF 2.x HID minidriver: `WUDFRd` is the lower filter, `MsHidUmdf`
provides the HID plumbing, and `hidclass.sys` is the kernel-mode client. There is
no KMDF component and no Virtual HID Framework (VHF) involvement, which is what
separates this package from `../NimbusHid` (a KMDF/VHF keyboard and mouse driver
for a different device class).

The package is modelled on the Microsoft UMDF 2 HID minidriver sample vendored at
`../NimbusHid/reference/vhidmini2/driver/umdf2/` and follows its structure.

### Identity and scope

The device reports NimbusPlay's own software VID/PID, `VID_4E42` / `PID_1001`.

It is a generic game pad. It does not emulate, identify as, or claim
compatibility with any licensed console peripheral, and it exposes no output
report — so no rumble, force feedback, adaptive trigger, or haptic capability is
declared or implied. PS5/DualSense is only an upstream *input source class* in
the platform's controller stack (see `nsdk::ctls::GamepadPhysicalFamily`); it is
not what this device is.

## Report layout

Top-level collection: Generic Desktop (`0x01`) / Game Pad (`0x05`). The report
descriptor is 132 bytes and declares two reports, both 16 bytes on the wire.

### Input report `0x01` — game pad state, device to host

| Off | Size | Field          | HID usage                         | Range           |
| --- | ---- | -------------- | --------------------------------- | --------------- |
| 0   | 1    | `ReportId`     | report ID prefix                  | `0x01`          |
| 1   | 1    | `Buttons0`     | Button 1..8                       | bit per button  |
| 2   | 1    | `Buttons1`     | Button 9..11 in bits 0..2         | bit per button  |
| 3   | 1    | `HatSwitch`    | Hat Switch in bits 0..3           | 0..7, 8 = null  |
| 4   | 2    | `LeftThumbX`   | Generic Desktop X                 | −32768..32767   |
| 6   | 2    | `LeftThumbY`   | Generic Desktop Y                 | −32768..32767   |
| 8   | 2    | `RightThumbX`  | Generic Desktop Rx                | −32768..32767   |
| 10  | 2    | `RightThumbY`  | Generic Desktop Ry                | −32768..32767   |
| 12  | 1    | `LeftTrigger`  | Generic Desktop Z                 | 0..255          |
| 13  | 1    | `RightTrigger` | Generic Desktop Rz                | 0..255          |
| 14  | 2    | `Reserved`     | constant padding                  | zero            |

Bits 3..7 of byte 2 and bits 4..7 of byte 3 are declared as constant padding, so
every field is byte aligned and the host can fill a `NIMBUS_GAMEPAD_STATE`
without bit packing. `NimbusGamepadHid.h` asserts the total report size and a
representative subset of the offsets above at compile time; the remainder follow
from `pshpack1` and fixed-width fields. The size assert is the load-bearing one,
because `hidclass` rejects reports whose length disagrees with the descriptor.

Buttons, in descriptor order: 1 face south, 2 face east, 3 face west, 4 face
north, 5 left shoulder, 6 right shoulder, 7 view, 8 menu, 9 left thumb click,
10 right thumb click, 11 guide. Hat values run clockwise from 0 = north in 45°
steps; 8 (or anything above 7) reads as centered.

Two conversion rules matter for whoever fills these bytes:

- Sticks are 16-bit signed so a released stick is exactly zero and no
  requantization is needed against the thumbstick range the platform's
  controller stack already carries. Triggers are 8-bit unsigned for the same
  reason.
- Per the HID usage tables the Y axes increase **downwards**. A host translating
  from a source whose Y increases upwards must negate `LeftThumbY` and
  `RightThumbY`.

Every axis stays on the Generic Desktop page, the right stick on Rx/Ry and the
triggers on Z/Rz. `Windows.Gaming.Input` does not classify a HID game pad by
usage assignment: past the Generic Desktop / Game Pad top-level collection that
gates enumeration, it maps controls from registry data under
`Control\GameInput\Devices` keyed by array index. The usage choice instead
decides whether *other* consumers see the axes. Unity's HID fallback creates a
control only for Button and Generic Desktop usages, so Simulation Controls
Brake/Accelerator would leave the triggers unreachable by any binding, and
DirectInput has named axis GUIDs only for X/Y/Z/Rx/Ry/Rz. Rx/Ry for the right
stick is additionally the convention Microsoft documents for XUSB devices.

### Output report `0x02` — state injection, host to device

A HID minidriver cannot expose custom IOCTLs or WMI, so a vendor-defined report
is the supported sideband channel. The host stream service calls
`HidD_SetOutputReport` with a `NIMBUS_GAMEPAD_CONTROL_REPORT` (report ID `0x02`
followed by the same 15-byte payload as above). The driver stores the state and
immediately completes one parked `IOCTL_HID_READ_REPORT` request, so there is no
polling timer between a published state and the game observing it.

This report lives in its own vendor-defined top-level collection, which
`hidclass` enumerates as a separate collection PDO (`&Col02`). That is what makes
it securable: Windows opens Generic Desktop game pad collections in shared mode,
so a control report inside the game pad collection would be writable by any
process in the session. The INF puts a `D:P(A;;GA;;;SY)(A;;GA;;;BA)` descriptor
on the control devnode. There is no read-back — an output report has no get path,
so a caller who can write the state still cannot read it.

Verify the descriptor with a non-elevated `CreateFile` against the `&Col02`
device interface before relying on it. Microsoft documents INF-time security for
a device matched by hardware ID, but not specifically for a `hidclass`-created
collection PDO.

## One device per player slot

Each slot is its own root-enumerated devnode. Hardware IDs are
`root\NimbusGamepadUm` (generic), `root\NimbusXboxUm`, `root\NimbusDualShock4Um`,
and `root\NimbusDualSenseUm`. The driver reads `PlayerSlot` and `HidProfile`
REG_DWORD values from the hardware key. Serial numbers are
`NIMBUZZ-GAMEPAD|XBOX|DS4|DUALSENSE-<slot>` so the host never opens a physical
pad. The INF seeds `PlayerSlot` to 0; the provisioning tool that creates each
devnode overwrites it. Values above `NIMBUS_GAMEPAD_MAX_PLAYER_SLOT` are rejected
and the device falls back to slot 0 rather than failing to start.

## Toolchain: the kits are restored, not taken from the machine

The Windows SDK and the WDK are separately downloadable but they are **not**
independently versionable. Microsoft's "Download the Windows Driver Kit (WDK)"
page states it twice: the SDK and WDK build numbers must match, and matching is
always required for the kits to work together. A mismatched pair is
unsupported, so there is no such thing as pinning the two halves to different
versions and papering over the difference.

This package therefore takes both kits from NuGet rather than from whatever is
installed on the build machine. `packages.config` pins them and
`Directory.Build.props` wires them in:

| Package                         | Version           | Supplies                                                     |
| ------------------------------- | ----------------- | ------------------------------------------------------------ |
| `Microsoft.Windows.SDK.CPP`     | `10.0.28000.2526` | SDK headers, `WindowsSdkDir`, the `TargetPlatformVersion` pin |
| `Microsoft.Windows.SDK.CPP.x64` | `10.0.28000.2526` | x64 import libraries                                          |
| `Microsoft.Windows.WDK.x64`     | `10.0.28000.2526` | driver props and targets, km headers, UMDF 2.33 stub library, `stampinf`, `Inf2Cat`, `infverif` |

`Microsoft.Windows.WDK.x64` depends on `Microsoft.Windows.SDK.cpp.x64` within a
single build number, so a mismatched pair cannot even be expressed here, and
the WDK package sets `WDKContentRoot` and `WDK_NuGet=true` itself. WDK
`10.1.28000.2526` is also the pairing documented for VS 2026, which is the
toolset this project builds with.

### Why not the machine's installed kits

The VS WDK integration derives `WDKContentRoot` in `Toolset.props` from
`HKLM\SOFTWARE\Microsoft\Windows Kits\Installed Roots@KitsRoot10`, falling back
to the `Wow6432Node` key only when the first is empty. A machine can have both.
When the 64-bit one names a directory holding only `App Certification Kit`,
`Catalogs` and `References`, the fallback is never reached and `WDKContentRoot`
silently names a tree with no `Include`, no `bin` and no `build` folder.
Everything downstream then misresolves at once, and none of the symptoms names
the cause:

- `WDKBinRoot` is `$(WDKContentRoot)bin\$(TargetPlatformVersion)`, so `stampinf`
  and `Inf2Cat` go missing.
- `MatchingWdkPresent` tests
  `$(WDKContentRoot)\Include\$(TargetPlatformVersion)\km\ntddk.h`, so
  `WindowsDriver.Common.targets` reports `A WDK corresponding to target version
  '...' was not found` while the WDK is in fact installed.

Restoring the kits removes that entire class of failure, because the package
sets the root instead of the registry. It is also what Microsoft's own
`Windows-driver-samples` repository does.

### What this project must never do

Do not set `WDKContentRoot`, `WDKBinRoot`, `KM_IncludePath` or `DDK_INC_PATH`
as environment variables, and do not assign `MatchingSdkPresent`,
`MatchingWdkPresent`, `WDKBuildFolder` or `LatestWdkPlatformVersion` as
properties. They are undocumented WDK internals. Forcing
`MatchingWdkPresent=true` in particular suppresses the consistency assertion
that exists to catch a mismatched pair, so it converts a clear early error into
an obscure later one. With the restored kits every one of these resolves
correctly on its own; `NimbusVerifyRestoredKits` asserts `WDK_NuGet` instead,
so an unrestored tree says to run the restore rather than blaming the machine.

Other pinned toolchain properties: `PlatformToolset` is
`WindowsUserModeDriver10.0`, `DriverType` is `UMDF`, UMDF is pinned to 2.33 via
`UMDF_VERSION_MAJOR`/`UMDF_VERSION_MINOR` (matching
`Lib\wdf\umdf\x64\2.33\WdfDriverStubUm.lib` in the pinned WDK), and stampinf
substitutes that pin into `UmdfLibraryVersion=$UMDFVERSION$` in the INF. Build
with VS 2026 (MSBuild 18.9.x).

## Building

`Release|x64` and `Debug|x64` are the configurations. Restore the kits once,
then build. From a VS 2026 developer command prompt in this directory:

```
nuget restore packages.config -PackagesDirectory packages
msbuild NimbusGamepadUm.vcxproj /p:Configuration=Release /p:Platform=x64
```

The restore needs `nuget.exe`; the `dotnet` CLI is documented as not working
with the WDK, and it does not support `packages.config` in any case. MSBuild
from VS 2026 is still required — restoring the kits removes the dependency on
machine-installed kits, not the dependency on the compiler.

No `/p:` overrides for the SDK or WDK version are needed or wanted, and no
environment variables have to be set. Output goes to `build\x64\Release\` next
to the project, which keeps a bare `msbuild` invocation working without a
solution to resolve `$(SolutionDir)`. `packages\` and `build\` are both
ignored by git.

`SignMode` is `Off`, so the build never touches certificates. The INF in this
folder is a build input: stampinf rewrites `DriverVer` and `$UMDFVERSION$` into
the copy in the output folder, and that copy is the installable one.

A successful build leaves a complete but **unsigned** package in
`build\x64\Release\NimbusGamepadUm\` — `NimbusGamepadUm.dll`,
`NimbusGamepadUm.inf` and `nimbusgamepadum.cat`. The catalog is produced by the
WDK's own `Inf2Cat` packaging step, which also runs the signability test;
`SignMode=Off` suppresses signing, not cataloguing. Signing that catalog and
installing or loading the driver remain separate credentialed steps that this
project deliberately does not perform.
