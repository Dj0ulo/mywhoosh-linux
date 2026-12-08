/*
 * Windows.Services.Store.StoreContext, for a prefix that has no Store.
 *
 * MyWhoosh 6.4 activates StoreContext at startup through C++/WinRT.  Wine has
 * no Windows.Services.Store, so RoGetActivationFactory fails, C++/WinRT throws
 * hresult_error, nothing catches it, and the game dies before its first frame.
 * This DLL is that activatable class: combase finds it through
 * HKLM\Software\Microsoft\WindowsRuntime\ActivatableClassId\
 * Windows.Services.Store.StoreContext\DllPath, which register-store.py writes.
 *
 * It answers what the game asks (read from its disassembly -- see README.md)
 * the way a Store with nothing for sale would:
 *
 *   GetDefault                         a StoreContext
 *   GetAppLicenseAsync                 completes with no license (null), which
 *                                      the game checks for and accepts
 *   RequestPurchaseAsync[...]          completes: StorePurchaseStatus.NetworkError
 *   ReportConsumableFulfillmentAsync   completes: StoreConsumableStatus.NetworkError
 *   GetConsumableBalanceRemainingAsync completes: StoreConsumableStatus.NetworkError
 *   IInitializeWithWindow              accepted (the purchase path requires it)
 *
 * Everything else returns E_NOTIMPL and logs it, so a future game build that
 * calls something new shows up in session.log by name.
 *
 * Every async operation is created already Completed, so C++/WinRT's .get()
 * never waits and co_await resumes inline.  A failed HRESULT from any call the
 * game makes here is a C++ exception in the game, and an unhandled one, so the
 * answers that matter succeed and carry their failure in a status field.
 *
 * Built like ../antbridge: no Windows SDK and no C runtime, so clang + lld and
 * MinGW-w64 both build it.  The few Windows types and functions it uses are
 * declared below; build.sh makes import libraries from the KERNEL32 and
 * COMBASE lines.
 */
#include <stddef.h>

typedef unsigned short WCHAR;
typedef int HRESULT;
typedef int BOOL;
typedef int INT32;
typedef unsigned int UINT32;
typedef unsigned long DWORD;
typedef unsigned short WORD;
typedef long long INT64;
typedef void *HANDLE;
typedef void *HWND;
typedef struct HSTRING__ *HSTRING;
typedef struct { DWORD Data1; WORD Data2, Data3; unsigned char Data4[8]; } GUID;
typedef struct { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; } SYSTEMTIME;

#define KERNEL32 __declspec(dllimport) __stdcall
KERNEL32 DWORD GetEnvironmentVariableW(const WCHAR *, WCHAR *, DWORD);
KERNEL32 HANDLE CreateFileW(const WCHAR *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
KERNEL32 BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
KERNEL32 HANDLE GetStdHandle(DWORD);
KERNEL32 void GetLocalTime(SYSTEMTIME *);
KERNEL32 HANDLE GetProcessHeap(void);
KERNEL32 void *HeapAlloc(HANDLE, DWORD, size_t);
KERNEL32 BOOL HeapFree(HANDLE, DWORD, void *);
KERNEL32 int WideCharToMultiByte(UINT32, DWORD, const WCHAR *, int, char *, int, const char *, BOOL *);

#define COMBASE __declspec(dllimport) __stdcall
COMBASE HRESULT WindowsCreateString(const WCHAR *, UINT32, HSTRING *);
COMBASE const WCHAR *WindowsGetStringRawBuffer(HSTRING, UINT32 *);

#define S_OK                      ((HRESULT)0)
#define S_FALSE                   ((HRESULT)1)
#define E_NOTIMPL                 ((HRESULT)0x80004001)
#define E_NOINTERFACE             ((HRESULT)0x80004002)
#define E_POINTER                 ((HRESULT)0x80004003)
#define E_OUTOFMEMORY             ((HRESULT)0x8007000E)
#define CLASS_E_CLASSNOTAVAILABLE ((HRESULT)0x80040111)
/* What ExtendedError says alongside a NetworkError: there is no Store here.
 * HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED). */
#define STORE_E_NO_STORE          ((HRESULT)0x80070032)

#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define FILE_APPEND_DATA     4
#define FILE_SHARE_RW        3
#define OPEN_ALWAYS          4
#define STD_ERROR_HANDLE     ((DWORD)-12)
#define HEAP_ZERO_MEMORY     8
#define CP_UTF8              65001

enum { AsyncStatus_Completed = 1 };
enum { BaseTrust = 0 };
enum { StorePurchaseStatus_NetworkError = 3 };
enum { StoreConsumableStatus_NetworkError = 2 };

/* No CRT, but the compiler may still emit calls to these. */
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

static long inc(long *v) { return __atomic_add_fetch(v, 1, __ATOMIC_SEQ_CST); }
static long dec(long *v) { return __atomic_sub_fetch(v, 1, __ATOMIC_SEQ_CST); }

static BOOL same_guid(const GUID *a, const GUID *b)
{
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    for (int i = 0; i < 16; i++) if (p[i] != q[i]) return 0;
    return 1;
}

static UINT32 wlen(const WCHAR *s) { UINT32 n = 0; while (s[n]) n++; return n; }

static const WCHAR CLASS_NAME[] = u"Windows.Services.Store.StoreContext";

static const GUID IID_IUnknown_ = {0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IInspectable_ = {0xaf86e2e0, 0xb12d, 0x4c6a, {0x9c, 0x5a, 0xd7, 0xaa, 0x65, 0x10, 0x1e, 0x90}};
static const GUID IID_IAgileObject_ = {0x94ea2b94, 0xe9cc, 0x49e0, {0xc0, 0xff, 0xee, 0x64, 0xca, 0x8f, 0x5b, 0x90}};
static const GUID IID_IActivationFactory_ = {0x00000035, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IAsyncInfo_ = {0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
static const GUID IID_IInitializeWithWindow = {0x3e68d4bd, 0x7135, 0x4d10, {0x80, 0x18, 0x9f, 0xb6, 0xd9, 0xf3, 0x3f, 0xa1}};
static const GUID IID_IStoreContextStatics = {0x9c06ee5f, 0x15c0, 0x4e72, {0x93, 0x30, 0xd6, 0x19, 0x1c, 0xeb, 0xd1, 0x9c}};
static const GUID IID_IStoreContext = {0xac98b6be, 0xf4fd, 0x4912, {0xba, 0xbd, 0x50, 0x35, 0xe5, 0xe8, 0xbc, 0xab}};
static const GUID IID_IStorePurchaseResult = {0xadd28552, 0xf96a, 0x463d, {0xa7, 0xbb, 0xc2, 0x0b, 0x4f, 0xca, 0x69, 0x52}};
static const GUID IID_IStoreConsumableResult = {0xea5dab72, 0x6a00, 0x4052, {0xbe, 0x5b, 0xbf, 0xda, 0xb4, 0x43, 0x33, 0x52}};
/* IAsyncOperation<T> for each T we hand out.  Parameterized IIDs, derived from
 * the type signatures the way WinRT does (README.md); the matching
 * AsyncOperationCompletedHandler<T> IIDs are in the game's binary, which is
 * what confirms the default-interface IIDs above. */
static const GUID IID_IAsyncOperation_StoreAppLicense = {0x3866370b, 0xafc6, 0x5d01, {0x84, 0xc2, 0x45, 0x74, 0x62, 0x8d, 0xe5, 0x39}};
static const GUID IID_IAsyncOperation_StorePurchaseResult = {0x33d8cc30, 0x78f5, 0x5f81, {0xaa, 0x2d, 0xa4, 0xfa, 0x2a, 0x3b, 0x1c, 0x68}};
static const GUID IID_IAsyncOperation_StoreConsumableResult = {0x873c497b, 0xc3f7, 0x5657, {0xb9, 0x21, 0x3e, 0x58, 0xce, 0x48, 0xee, 0x50}};

/* A COM object, as callers see it: a pointer to its vtable. */
typedef struct { void **vtbl; } object;
#define CALL(obj, slot, type, ...) ((type)((object *)(obj))->vtbl[slot])(obj, ##__VA_ARGS__)

/* ------------------------------------------------------------------ logging */

/* A line is built from pieces: no CRT means no printf. */
struct line { char buf[400]; int n; };

static void put(struct line *l, const char *s)
{
    while (*s && l->n < (int)sizeof(l->buf) - 1) l->buf[l->n++] = *s++;
}
static void put_dec(struct line *l, unsigned v, int width)
{
    char d[12];
    int n = 0;
    do { d[n++] = '0' + v % 10; v /= 10; } while (v || n < width);
    while (n && l->n < (int)sizeof(l->buf) - 1) l->buf[l->n++] = d[--n];
}
static void put_hex(struct line *l, unsigned v, int width)
{
    while (width--) { char c[2] = {"0123456789abcdef"[(v >> (width * 4)) & 15], 0}; put(l, c); }
}
static void put_hstring(struct line *l, HSTRING s)
{
    UINT32 len;
    const WCHAR *w = WindowsGetStringRawBuffer(s, &len);
    int room = (int)sizeof(l->buf) - 1 - l->n;
    int n = room > 0 ? WideCharToMultiByte(CP_UTF8, 0, w, (int)len, l->buf + l->n, room, NULL, NULL) : 0;
    if (n > 0) l->n += n;
}
static void put_guid(struct line *l, const GUID *g)
{
    put(l, "{"); put_hex(l, g->Data1, 8); put(l, "-"); put_hex(l, g->Data2, 4); put(l, "-");
    put_hex(l, g->Data3, 4); put(l, "-");
    for (int i = 0; i < 8; i++) { if (i == 2) put(l, "-"); put_hex(l, g->Data4[i], 2); }
    put(l, "}");
}

static void begin(struct line *l)
{
    SYSTEMTIME t;
    GetLocalTime(&t);
    l->n = 0;
    put(l, "["); put_dec(l, t.wHour, 2); put(l, ":"); put_dec(l, t.wMinute, 2); put(l, ":");
    put_dec(l, t.wSecond, 2); put(l, "."); put_dec(l, t.wMilliseconds, 3); put(l, " storeshim] ");
}

/* MYWHOOSH_SHIM_LOG is a Unix path, shared with the helper and the managed
 * shims; inside the prefix that is Z: plus the path.  Logging must never take
 * the game down, so every failure here is silent. */
static void end(struct line *l)
{
    static HANDLE file = INVALID_HANDLE_VALUE;
    static long opened;
    DWORD written;

    if (!__atomic_exchange_n(&opened, 1, __ATOMIC_SEQ_CST))
    {
        WCHAR path[300], win[304];
        DWORD len = GetEnvironmentVariableW(u"MYWHOOSH_SHIM_LOG", path, 300);
        if (len && len < 300)
        {
            const WCHAR *p = path;
            if (path[0] == '/')
            {
                WCHAR *q = win;
                *q++ = 'Z'; *q++ = ':';
                for (; *p; p++) *q++ = *p == '/' ? '\\' : *p;
                *q = 0;
                p = win;
            }
            file = CreateFileW(p, FILE_APPEND_DATA, FILE_SHARE_RW, NULL, OPEN_ALWAYS, 0, NULL);
        }
    }
    l->buf[l->n++] = '\n';
    WriteFile(file != INVALID_HANDLE_VALUE ? file : GetStdHandle(STD_ERROR_HANDLE), l->buf, l->n, &written, NULL);
}

static void say(const char *a, const char *b)
{
    struct line l;
    begin(&l); put(&l, a); put(&l, b); end(&l);
}

/* ------------------------------------------------------- shared IInspectable */

static HRESULT inspectable_GetIids(void *iface, UINT32 *count, GUID **iids)
{
    *count = 0;
    *iids = NULL;
    return S_OK;
}

static HRESULT inspectable_GetTrustLevel(void *iface, int *level)
{
    *level = BaseTrust;
    return S_OK;
}

static BOOL is_base(const GUID *iid)
{
    return same_guid(iid, &IID_IUnknown_) || same_guid(iid, &IID_IInspectable_)
        || same_guid(iid, &IID_IAgileObject_);
}

/* ------------------------------------------------------------ async results */

/* One object for IAsyncOperation<T> of any T: the IID says which T, and the
 * result is whatever interface pointer GetResults should hand back (or null). */
struct async_op
{
    void **op_vtbl;     /* IAsyncOperation<T> */
    void **info_vtbl;   /* IAsyncInfo */
    long refs;
    const GUID *iid;
    object *result;
};

#define OP_FROM_INFO(p) ((struct async_op *)((char *)(p) - offsetof(struct async_op, info_vtbl)))

static HRESULT op_QueryInterface(void *iface, const GUID *iid, void **out)
{
    struct async_op *op = iface;
    if (is_base(iid) || same_guid(iid, op->iid)) *out = &op->op_vtbl;
    else if (same_guid(iid, &IID_IAsyncInfo_)) *out = &op->info_vtbl;
    else { *out = NULL; return E_NOINTERFACE; }
    inc(&op->refs);
    return S_OK;
}

static UINT32 op_AddRef(void *iface)
{
    return inc(&((struct async_op *)iface)->refs);
}

static UINT32 op_Release(void *iface)
{
    struct async_op *op = iface;
    long refs = dec(&op->refs);
    if (!refs)
    {
        if (op->result) CALL(op->result, 2, UINT32 (*)(void *));
        HeapFree(GetProcessHeap(), 0, op);
    }
    return refs;
}

static HRESULT op_GetRuntimeClassName(void *iface, HSTRING *name)
{
    static const WCHAR s[] = u"Windows.Foundation.IAsyncOperation`1";
    return WindowsCreateString(s, wlen(s), name);
}

/* Already complete: a handler set now runs now, as it does on Windows.
 * AsyncOperationCompletedHandler<T> is IUnknown, then Invoke. */
static HRESULT op_put_Completed(void *iface, object *handler)
{
    if (!handler) return E_POINTER;
    CALL(handler, 3, HRESULT (*)(void *, void *, int), iface, AsyncStatus_Completed);
    return S_OK;
}

static HRESULT op_get_Completed(void *iface, object **handler)
{
    *handler = NULL;
    return S_OK;
}

static HRESULT op_GetResults(void *iface, object **result)
{
    struct async_op *op = iface;
    if ((*result = op->result)) CALL(op->result, 1, UINT32 (*)(void *));
    return S_OK;
}

static void *op_vtbl[] =
{
    op_QueryInterface, op_AddRef, op_Release,
    inspectable_GetIids, op_GetRuntimeClassName, inspectable_GetTrustLevel,
    op_put_Completed, op_get_Completed, op_GetResults,
};

static HRESULT info_QueryInterface(void *iface, const GUID *iid, void **out)
{
    return op_QueryInterface(OP_FROM_INFO(iface), iid, out);
}
static UINT32 info_AddRef(void *iface) { return op_AddRef(OP_FROM_INFO(iface)); }
static UINT32 info_Release(void *iface) { return op_Release(OP_FROM_INFO(iface)); }
static HRESULT info_get_Id(void *iface, UINT32 *id) { *id = 1; return S_OK; }
static HRESULT info_get_Status(void *iface, int *status) { *status = AsyncStatus_Completed; return S_OK; }
static HRESULT info_get_ErrorCode(void *iface, HRESULT *code) { *code = S_OK; return S_OK; }
static HRESULT info_Cancel(void *iface) { return S_OK; }
static HRESULT info_Close(void *iface) { return S_OK; }

static void *info_vtbl[] =
{
    info_QueryInterface, info_AddRef, info_Release,
    inspectable_GetIids, op_GetRuntimeClassName, inspectable_GetTrustLevel,
    info_get_Id, info_get_Status, info_get_ErrorCode, info_Cancel, info_Close,
};

/* Takes over the caller's reference to result. */
static HRESULT completed(const GUID *iid, object *result, void **out)
{
    struct async_op *op = HeapAlloc(GetProcessHeap(), 0, sizeof(*op));
    if (!op)
    {
        if (result) CALL(result, 2, UINT32 (*)(void *));
        *out = NULL;
        return E_OUTOFMEMORY;
    }
    op->op_vtbl = op_vtbl;
    op->info_vtbl = info_vtbl;
    op->refs = 1;
    op->iid = iid;
    op->result = result;
    *out = op;
    return S_OK;
}

/* ------------------------------------------- StorePurchaseResult and friends */

/* Both result classes are a status and an error, plus (for consumables) the
 * tracking id the caller sent; one object serves either. */
struct result
{
    void **vtbl;
    long refs;
    const GUID *iid;
    const WCHAR *class_name;
    INT32 status;
    GUID tracking_id;
};

static HRESULT result_QueryInterface(void *iface, const GUID *iid, void **out)
{
    struct result *r = iface;
    if (!is_base(iid) && !same_guid(iid, r->iid)) { *out = NULL; return E_NOINTERFACE; }
    inc(&r->refs);
    *out = r;
    return S_OK;
}
static UINT32 result_AddRef(void *iface) { return inc(&((struct result *)iface)->refs); }
static UINT32 result_Release(void *iface)
{
    struct result *r = iface;
    long refs = dec(&r->refs);
    if (!refs) HeapFree(GetProcessHeap(), 0, r);
    return refs;
}
static HRESULT result_GetRuntimeClassName(void *iface, HSTRING *name)
{
    const WCHAR *s = ((struct result *)iface)->class_name;
    return WindowsCreateString(s, wlen(s), name);
}
static HRESULT result_get_Status(void *iface, INT32 *status)
{
    *status = ((struct result *)iface)->status;
    return S_OK;
}
static HRESULT result_get_ExtendedError(void *iface, HRESULT *error)
{
    *error = STORE_E_NO_STORE;
    return S_OK;
}
static HRESULT result_get_TrackingId(void *iface, GUID *id)
{
    *id = ((struct result *)iface)->tracking_id;
    return S_OK;
}
static HRESULT result_get_BalanceRemaining(void *iface, UINT32 *balance)
{
    *balance = 0;
    return S_OK;
}

/* IStorePurchaseResult: Status, ExtendedError */
static void *purchase_vtbl[] =
{
    result_QueryInterface, result_AddRef, result_Release,
    inspectable_GetIids, result_GetRuntimeClassName, inspectable_GetTrustLevel,
    result_get_Status, result_get_ExtendedError,
};

/* IStoreConsumableResult: Status, TrackingId, BalanceRemaining, ExtendedError */
static void *consumable_vtbl[] =
{
    result_QueryInterface, result_AddRef, result_Release,
    inspectable_GetIids, result_GetRuntimeClassName, inspectable_GetTrustLevel,
    result_get_Status, result_get_TrackingId, result_get_BalanceRemaining, result_get_ExtendedError,
};

static object *new_result(void **vtbl, const GUID *iid, const WCHAR *class_name,
                          INT32 status, const GUID *tracking_id)
{
    struct result *r = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(*r));
    if (!r) return NULL;
    r->vtbl = vtbl;
    r->refs = 1;
    r->iid = iid;
    r->class_name = class_name;
    r->status = status;
    if (tracking_id) r->tracking_id = *tracking_id;
    return (object *)r;
}

static HRESULT purchase_failed(void **out)
{
    object *r = new_result(purchase_vtbl, &IID_IStorePurchaseResult,
                           u"Windows.Services.Store.StorePurchaseResult",
                           StorePurchaseStatus_NetworkError, NULL);
    if (!r) { *out = NULL; return E_OUTOFMEMORY; }
    return completed(&IID_IAsyncOperation_StorePurchaseResult, r, out);
}

static HRESULT consumable_failed(const GUID *tracking_id, void **out)
{
    object *r = new_result(consumable_vtbl, &IID_IStoreConsumableResult,
                           u"Windows.Services.Store.StoreConsumableResult",
                           StoreConsumableStatus_NetworkError, tracking_id);
    if (!r) { *out = NULL; return E_OUTOFMEMORY; }
    return completed(&IID_IAsyncOperation_StoreConsumableResult, r, out);
}

/* -------------------------------------------------------------- StoreContext */

/* One context for the process, as GetDefault is on Windows; it is never freed,
 * so its reference count is only for show. */
static struct context
{
    void **vtbl;        /* IStoreContext */
    void **init_vtbl;   /* IInitializeWithWindow */
} context;  /* tentative: initialized once the vtables exist, below */

static HRESULT ctx_QueryInterface(void *iface, const GUID *iid, void **out)
{
    if (is_base(iid) || same_guid(iid, &IID_IStoreContext)) *out = &context.vtbl;
    else if (same_guid(iid, &IID_IInitializeWithWindow)) *out = &context.init_vtbl;
    else
    {
        struct line l;
        begin(&l); put(&l, "StoreContext has no "); put_guid(&l, iid); end(&l);
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}
static UINT32 ctx_AddRef(void *iface) { return 2; }
static UINT32 ctx_Release(void *iface) { return 1; }
static HRESULT ctx_GetRuntimeClassName(void *iface, HSTRING *name)
{
    return WindowsCreateString(CLASS_NAME, wlen(CLASS_NAME), name);
}

static HRESULT not_implemented(const char *what, void **out)
{
    say(what, " is not implemented");
    if (out) *out = NULL;
    return E_NOTIMPL;
}

static HRESULT ctx_get_User(void *iface, void **user)
{
    *user = NULL;   /* a single-user app's context has no User */
    return S_OK;
}
static HRESULT ctx_add_OfflineLicensesChanged(void *iface, void *handler, INT64 *token)
{
    *token = 1;     /* never raised: no licences here ever change */
    return S_OK;
}
static HRESULT ctx_remove_OfflineLicensesChanged(void *iface, INT64 token) { return S_OK; }
static HRESULT ctx_GetCustomerPurchaseIdAsync(void *iface, HSTRING ticket, HSTRING user, void **op)
{
    return not_implemented("StoreContext.GetCustomerPurchaseIdAsync", op);
}
static HRESULT ctx_GetCustomerCollectionsIdAsync(void *iface, HSTRING ticket, HSTRING user, void **op)
{
    return not_implemented("StoreContext.GetCustomerCollectionsIdAsync", op);
}
static HRESULT ctx_GetAppLicenseAsync(void *iface, void **op)
{
    say("GetAppLicenseAsync -> no license (there is no Store in this prefix)", "");
    return completed(&IID_IAsyncOperation_StoreAppLicense, NULL, op);
}
static HRESULT ctx_GetStoreProductForCurrentAppAsync(void *iface, void **op)
{
    return not_implemented("StoreContext.GetStoreProductForCurrentAppAsync", op);
}
static HRESULT ctx_GetStoreProductsAsync(void *iface, void *kinds, void *ids, void **op)
{
    return not_implemented("StoreContext.GetStoreProductsAsync", op);
}
static HRESULT ctx_GetAssociatedStoreProductsAsync(void *iface, void *kinds, void **op)
{
    return not_implemented("StoreContext.GetAssociatedStoreProductsAsync", op);
}
static HRESULT ctx_GetAssociatedStoreProductsWithPagingAsync(void *iface, void *kinds, UINT32 max, void **op)
{
    return not_implemented("StoreContext.GetAssociatedStoreProductsWithPagingAsync", op);
}
static HRESULT ctx_GetUserCollectionAsync(void *iface, void *kinds, void **op)
{
    return not_implemented("StoreContext.GetUserCollectionAsync", op);
}
static HRESULT ctx_GetUserCollectionWithPagingAsync(void *iface, void *kinds, UINT32 max, void **op)
{
    return not_implemented("StoreContext.GetUserCollectionWithPagingAsync", op);
}
/* GUID is 16 bytes, so the x64 ABI passes it by reference -- the same on
 * both toolchains. */
static HRESULT ctx_ReportConsumableFulfillmentAsync(void *iface, HSTRING id, UINT32 quantity,
                                                    GUID tracking_id, void **op)
{
    struct line l;
    begin(&l); put(&l, "ReportConsumableFulfillmentAsync("); put_hstring(&l, id); put(&l, ", ");
    put_dec(&l, quantity, 1); put(&l, ") -> NetworkError"); end(&l);
    return consumable_failed(&tracking_id, op);
}
static HRESULT ctx_GetConsumableBalanceRemainingAsync(void *iface, HSTRING id, void **op)
{
    struct line l;
    begin(&l); put(&l, "GetConsumableBalanceRemainingAsync("); put_hstring(&l, id);
    put(&l, ") -> NetworkError"); end(&l);
    return consumable_failed(NULL, op);
}
static HRESULT ctx_AcquireStoreLicenseForOptionalPackageAsync(void *iface, void *package, void **op)
{
    return not_implemented("StoreContext.AcquireStoreLicenseForOptionalPackageAsync", op);
}
static HRESULT ctx_RequestPurchaseAsync(void *iface, HSTRING id, void **op)
{
    struct line l;
    begin(&l); put(&l, "RequestPurchaseAsync("); put_hstring(&l, id);
    put(&l, ") -> NetworkError: purchases need the Microsoft Store"); end(&l);
    return purchase_failed(op);
}
static HRESULT ctx_RequestPurchaseWithPurchasePropertiesAsync(void *iface, HSTRING id, void *props, void **op)
{
    struct line l;
    begin(&l); put(&l, "RequestPurchaseAsync("); put_hstring(&l, id);
    put(&l, ", properties) -> NetworkError: purchases need the Microsoft Store"); end(&l);
    return purchase_failed(op);
}
static HRESULT ctx_GetAppAndOptionalStorePackageUpdatesAsync(void *iface, void **op)
{
    return not_implemented("StoreContext.GetAppAndOptionalStorePackageUpdatesAsync", op);
}
static HRESULT ctx_RequestDownloadAndInstallStorePackageUpdatesAsync(void *iface, void *updates, void **op)
{
    return not_implemented("StoreContext.RequestDownloadAndInstallStorePackageUpdatesAsync", op);
}
static HRESULT ctx_RequestDownloadAndInstallStorePackagesAsync(void *iface, void *ids, void **op)
{
    return not_implemented("StoreContext.RequestDownloadAndInstallStorePackagesAsync", op);
}

/* IStoreContext, in declaration order (windows.services.store.idl). */
static void *ctx_vtbl[] =
{
    ctx_QueryInterface, ctx_AddRef, ctx_Release,
    inspectable_GetIids, ctx_GetRuntimeClassName, inspectable_GetTrustLevel,
    ctx_get_User,                                       /*  6 */
    ctx_add_OfflineLicensesChanged,
    ctx_remove_OfflineLicensesChanged,
    ctx_GetCustomerPurchaseIdAsync,
    ctx_GetCustomerCollectionsIdAsync,
    ctx_GetAppLicenseAsync,                             /* 11: at startup */
    ctx_GetStoreProductForCurrentAppAsync,
    ctx_GetStoreProductsAsync,
    ctx_GetAssociatedStoreProductsAsync,
    ctx_GetAssociatedStoreProductsWithPagingAsync,
    ctx_GetUserCollectionAsync,
    ctx_GetUserCollectionWithPagingAsync,
    ctx_ReportConsumableFulfillmentAsync,               /* 18 */
    ctx_GetConsumableBalanceRemainingAsync,
    ctx_AcquireStoreLicenseForOptionalPackageAsync,
    ctx_RequestPurchaseAsync,                           /* 21 */
    ctx_RequestPurchaseWithPurchasePropertiesAsync,
    ctx_GetAppAndOptionalStorePackageUpdatesAsync,
    ctx_RequestDownloadAndInstallStorePackageUpdatesAsync,
    ctx_RequestDownloadAndInstallStorePackagesAsync,
};

/* IInitializeWithWindow: IUnknown, Initialize(HWND).  The game hands its
 * window over before a purchase, and treats a failed QI as fatal. */
static HRESULT init_QueryInterface(void *iface, const GUID *iid, void **out)
{
    return ctx_QueryInterface(&context, iid, out);
}
static HRESULT init_Initialize(void *iface, HWND hwnd) { return S_OK; }
static void *init_vtbl[] = { init_QueryInterface, ctx_AddRef, ctx_Release, init_Initialize };

static struct context context = { ctx_vtbl, init_vtbl };

/* ------------------------------------------------------------------ factory */

static struct factory
{
    void **vtbl;            /* IActivationFactory */
    void **statics_vtbl;    /* IStoreContextStatics */
} factory;  /* tentative, as context */

static HRESULT factory_QueryInterface(void *iface, const GUID *iid, void **out)
{
    if (is_base(iid) || same_guid(iid, &IID_IActivationFactory_)) *out = &factory.vtbl;
    else if (same_guid(iid, &IID_IStoreContextStatics)) *out = &factory.statics_vtbl;
    else { *out = NULL; return E_NOINTERFACE; }
    return S_OK;
}
static UINT32 factory_AddRef(void *iface) { return 2; }
static UINT32 factory_Release(void *iface) { return 1; }
static HRESULT factory_ActivateInstance(void *iface, void **out)
{
    *out = NULL;    /* StoreContext has no constructor */
    return E_NOTIMPL;
}

static void *factory_vtbl[] =
{
    factory_QueryInterface, factory_AddRef, factory_Release,
    inspectable_GetIids, ctx_GetRuntimeClassName, inspectable_GetTrustLevel,
    factory_ActivateInstance,
};

static HRESULT statics_QueryInterface(void *iface, const GUID *iid, void **out)
{
    return factory_QueryInterface(&factory, iid, out);
}
static HRESULT statics_GetDefault(void *iface, void **out)
{
    static long logged;
    if (!__atomic_exchange_n(&logged, 1, __ATOMIC_SEQ_CST))
        say("StoreContext.GetDefault: no Store here; answering as one with nothing to sell", "");
    *out = &context;
    return S_OK;
}
static HRESULT statics_GetForUser(void *iface, void *user, void **out)
{
    return statics_GetDefault(iface, out);
}

static void *statics_vtbl[] =
{
    statics_QueryInterface, factory_AddRef, factory_Release,
    inspectable_GetIids, ctx_GetRuntimeClassName, inspectable_GetTrustLevel,
    statics_GetDefault, statics_GetForUser,
};

static struct factory factory = { factory_vtbl, statics_vtbl };

/* ------------------------------------------------------------------ exports */

__declspec(dllexport) HRESULT __stdcall DllGetActivationFactory(HSTRING class_id, void **out)
{
    const WCHAR *name = WindowsGetStringRawBuffer(class_id, NULL);
    UINT32 i = 0;

    if (name) while (name[i] && name[i] == CLASS_NAME[i]) i++;
    if (!name || name[i] || CLASS_NAME[i])
    {
        *out = NULL;
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    *out = &factory;
    return S_OK;
}

__declspec(dllexport) HRESULT __stdcall DllCanUnloadNow(void)
{
    return S_FALSE;
}

BOOL __stdcall DllMain(HANDLE instance, DWORD reason, void *reserved)
{
    return 1;
}
