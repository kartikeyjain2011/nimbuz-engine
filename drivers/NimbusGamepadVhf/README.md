# NimbusGamepadVhf

`NimbusGamepadVhf` is the Windows production-path source driver for virtual
gamepads. It is a KMDF driver using Microsoft Virtual HID Framework (VHF), not
a root-enumerated HID profile that is rewritten at runtime.

## Lifecycle

- The root device, `root\NimbusGamepadVhf`, exposes only a restricted control
  interface to LocalSystem.
- On a controller lease, the stream service requests a closed profile and slot.
- The driver uses `VhfCreate` and `VhfStart` to create one HID child with the
  profile's report descriptor and VID/PID.
- Input reports are fixed-size and validated before `VhfReadReportSubmit`.
- On detach, or when the creating control handle closes, `VhfDelete(TRUE)`
  removes the HID child synchronously. No gamepad child is retained as stale
  state.

The profiles are Xbox HID (`045E:028E`), DualShock 4 (`054C:05C4`), and
DualSense (`054C:0CE6`). Xbox HID does not itself create an XInput slot; games
that require XInput still need an approved XUSB-compatible virtual-controller
provider. The retired ViGEmBus path may remain only as a compatibility fallback,
not this driver's foundation.

## Security boundary

The public control protocol accepts only the three fixed profiles, four slots,
and 16- or 64-byte input reports with report ID `0x01`. It does not accept a
caller-provided descriptor, vendor/product ID, or arbitrary kernel pointer.
The INF restricts the source device to LocalSystem and Administrators, and the
driver automatically destroys all slots owned by a closed control file object.

## Build and signing

This is a kernel-mode driver. It requires the pinned Windows SDK/WDK packages:

```powershell
nuget restore packages.config -PackagesDirectory packages
msbuild .\driver\NimbusGamepadVhf.vcxproj /p:Configuration=Release /p:Platform=x64
```

An internal Authenticode certificate is not sufficient to install this `.sys`
on a retail Windows 11 guest with Secure Boot. Submit the package through
Microsoft Hardware Dev Center attestation signing (or WHCP/HLK signing) before
any VM installation. Never enable test signing or disable Secure Boot to bypass
that requirement.
