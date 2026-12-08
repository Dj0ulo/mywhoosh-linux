/*
 * storetest.exe: drive MyWhooshStore.dll through combase the way MyWhoosh
 * does, under Wine, with no game.  test.sh registers the DLL in a scratch
 * prefix and runs this; it prints one line per check and exits non-zero if
 * any fails.
 *
 * Freestanding like storecontext.c, so either toolchain builds it.
 */
#include <stddef.h>

typedef unsigned short WCHAR;
typedef int HRESULT;
typedef int BOOL;
typedef unsigned int UINT32;
typedef unsigned long DWORD;
typedef unsigned short WORD;
typedef void *HANDLE;
typedef struct HSTRING__ *HSTRING;
typedef struct { DWORD Data1; WORD Data2, Data3; unsigned char Data4[8]; } GUID;

#define KERNEL32 __declspec(dllimport) __stdcall
KERNEL32 HANDLE GetStdHandle(DWORD);
KERNEL32 BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
KERNEL32 void ExitProcess(UINT32);

#define COMBASE __declspec(dllimport) __stdcall
COMBASE HRESULT RoInitialize(int);
COMBASE HRESULT RoGetActivationFactory(HSTRING, const GUID *, void **);
COMBASE HRESULT WindowsCreateString(const WCHAR *, UINT32, HSTRING *);

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

typedef struct { void **vtbl; } object;
#define CALL(obj, slot, type, ...) ((type)((object *)(obj))->vtbl[slot])(obj, ##__VA_ARGS__)
typedef HRESULT (*get_t)(void *, void *);
typedef HRESULT (*qi_t)(void *, const GUID *, void **);

static const GUID IID_IStoreContextStatics = {0x9c06ee5f, 0x15c0, 0x4e72, {0x93, 0x30, 0xd6, 0x19, 0x1c, 0xeb, 0xd1, 0x9c}};
static const GUID IID_IAgileObject = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID IID_IAsyncInfo = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IInitializeWithWindow = {0x3e68d4bd, 0x7135, 0x4d10, {0x80, 0x18, 0x9f, 0xb6, 0xd9, 0xf3, 0x3f, 0xa1}};
static const GUID IID_IAsyncOperation_StoreAppLicense = {0x3866370b, 0xafc6, 0x5d01, {0x84, 0xc2, 0x45, 0x74, 0x62, 0x8d, 0xe5, 0x39}};
static const GUID TRACKING = {0x12345678, 0x9abc, 0xdef0, {1, 2, 3, 4, 5, 6, 7, 8}};

static int failures;

static void out(const char *s)
{
    DWORD n = 0, w;
    while (s[n]) n++;
    WriteFile(GetStdHandle((DWORD)-11), s, n, &w, NULL);
}

static void check(int ok, const char *what)
{
    out(ok ? "ok    " : "FAIL  ");
    out(what);
    out("\n");
    if (!ok) failures++;
}

/* The completed handler the game would pass: counts its Invoke. */
static int invoked;
static HRESULT h_qi(void *s, const GUID *i, void **o) { *o = s; return 0; }
static UINT32 h_ref(void *s) { return 1; }
static HRESULT h_invoke(void *s, void *op, int status) { invoked = status; return 0; }
static void *handler_vtbl[] = { h_qi, h_ref, h_ref, h_invoke };
static object handler = { handler_vtbl };

/* IAsyncOperation<T>.get(), as C++/WinRT does it: IAsyncInfo.Status, then GetResults. */
static HRESULT get(void *op, void **result)
{
    void *info = NULL;
    int status = -1;
    HRESULT hr = CALL(op, 0, qi_t, &IID_IAsyncInfo, &info);
    if (hr) return hr;
    CALL(info, 7, get_t, &status);  /* get_Status */
    CALL(info, 2, UINT32 (*)(void *));
    if (status != 1) return -1;
    return CALL(op, 8, get_t, result);
}

static const WCHAR NAME[] = u"Windows.Services.Store.StoreContext";
static const WCHAR PRODUCT[] = u"9NBLGGH4R315";

void entry(void)
{
    HSTRING name, product;
    void *statics = NULL, *ctx = NULL, *op = NULL, *res = NULL, *p = NULL;
    int status = -1;
    UINT32 balance = 99;
    GUID id = {0};
    HRESULT hr;

    RoInitialize(1);
    WindowsCreateString(NAME, sizeof(NAME) / 2 - 1, &name);
    WindowsCreateString(PRODUCT, sizeof(PRODUCT) / 2 - 1, &product);

    hr = RoGetActivationFactory(name, &IID_IStoreContextStatics, &statics);
    check(!hr && statics, "RoGetActivationFactory(StoreContext, IStoreContextStatics)");
    if (hr || !statics) ExitProcess(1);
    check(!CALL(statics, 0, qi_t, &IID_IAgileObject, &p) && p, "factory is agile");

    check(!CALL(statics, 6, get_t, &ctx) && ctx, "GetDefault");
    check(!CALL(ctx, 0, qi_t, &IID_IInitializeWithWindow, &p) && p, "QI IInitializeWithWindow");
    check(!CALL(p, 3, HRESULT (*)(void *, void *), (void *)0), "IInitializeWithWindow.Initialize");

    check(!CALL(ctx, 11, get_t, &op) && op, "GetAppLicenseAsync");
    check(!CALL(op, 0, qi_t, &IID_IAsyncOperation_StoreAppLicense, &p) && p,
          "... is an IAsyncOperation<StoreAppLicense>");
    res = (void *)1;
    check(!get(op, &res) && !res, "... completes with no license");
    check(!CALL(op, 6, get_t, &handler) && invoked == 1, "... runs a Completed handler at once");
    CALL(op, 2, UINT32 (*)(void *));

    check(!CALL(ctx, 21, HRESULT (*)(void *, HSTRING, void **), product, &op) && op, "RequestPurchaseAsync");
    check(!get(op, &res) && res, "... completes with a StorePurchaseResult");
    check(!CALL(res, 6, get_t, &status) && status == 3, "... status NetworkError");
    CALL(res, 2, UINT32 (*)(void *));
    CALL(op, 2, UINT32 (*)(void *));

    check(!CALL(ctx, 18, HRESULT (*)(void *, HSTRING, UINT32, GUID, void **), product, 1, TRACKING, &op) && op,
          "ReportConsumableFulfillmentAsync");
    check(!get(op, &res) && res, "... completes with a StoreConsumableResult");
    status = -1;
    check(!CALL(res, 6, get_t, &status) && status == 2, "... status NetworkError");
    check(!CALL(res, 7, get_t, &id) && id.Data1 == TRACKING.Data1 && id.Data4[7] == TRACKING.Data4[7],
          "... tracking id passed through");
    check(!CALL(res, 8, get_t, &balance) && balance == 0, "... balance 0");
    CALL(res, 2, UINT32 (*)(void *));
    CALL(op, 2, UINT32 (*)(void *));

    check(CALL(ctx, 13, HRESULT (*)(void *, void *, void *, void **), (void *)0, (void *)0, &op) && !op,
          "anything else: E_NOTIMPL, no object");

    out(failures ? "FAILED\n" : "all passed\n");
    ExitProcess(failures != 0);
}
