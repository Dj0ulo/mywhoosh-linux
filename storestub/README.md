# storestub

MyWhoosh 6.4 calls `StoreContext.GetDefault().GetAppLicenseAsync()` at startup.
Wine has no `Windows.Services.Store`, activation fails with REGDB_E_CLASSNOTREG
(0x80040154) and C++/WinRT throws an unhandled `hresult_error` -> UE crash
reporter (issue #38). This DLL registers a minimal StoreContext that returns a
completed operation with an active, non-trial StoreAppLicense.

    ./build.sh && ./install.sh ~/Games/mywhoosh

Calls are logged to `C:\users\steamuser\storestub.log` (override with
`MYWHOOSH_STORE_LOG`). Unimplemented slots are logged and return E_NOTIMPL.
