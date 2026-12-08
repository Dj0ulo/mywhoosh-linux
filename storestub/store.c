// windows.services.store.dll — minimal Windows.Services.Store.StoreContext for Wine.
//
// MyWhoosh >= 6.4 calls StoreContext.GetDefault().GetAppLicenseAsync() at
// startup. Wine has no Windows.Services.Store, so activation fails with
// REGDB_E_CLASSNOTREG and C++/WinRT throws an unhandled hresult_error.
// This answers with an already-completed operation carrying an active,
// non-trial licence. Unknown calls are logged and fail softly.
//
// Log: C:\users\steamuser\storestub.log (or $MYWHOOSH_STORE_LOG).
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>

#define E_NOTIMPL_ ((HRESULT)0x80004001L)

static void logf_(const char *fmt, ...) {
    char path[MAX_PATH];
    if (!GetEnvironmentVariableA("MYWHOOSH_STORE_LOG", path, sizeof path))
        strcpy(path, "C:\\users\\steamuser\\storestub.log");
    FILE *f = fopen(path, "a");
    if (!f) return;
    SYSTEMTIME t; GetLocalTime(&t);
    fprintf(f, "[%02d:%02d:%02d store] ", t.wHour, t.wMinute, t.wSecond);
    va_list ap; va_start(ap, fmt); vfprintf(f, fmt, ap); va_end(ap);
    fputc('\n', f); fclose(f);
}

static void guidstr(const GUID *g, char *o) {
    sprintf(o, "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", g->Data1, g->Data2, g->Data3,
            g->Data4[0], g->Data4[1], g->Data4[2], g->Data4[3], g->Data4[4], g->Data4[5], g->Data4[6], g->Data4[7]);
}

static const GUID IID_IUnknown_ = {0x00000000,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID IID_IInspectable_ = {0xaf86e2e0,0xb12d,0x4c6a,{0x9c,0x5a,0xd7,0xaa,0x65,0x10,0x1e,0x90}};
static const GUID IID_IAgileObject_ = {0x94ea2b94,0xe9cc,0x49e0,{0xc0,0xff,0xee,0x64,0xca,0x8f,0x5b,0x90}};
static const GUID IID_IActivationFactory_ = {0x00000035,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID IID_IAsyncInfo_ = {0x00000036,0,0,{0xc0,0,0,0,0,0,0,0x46}};
static const GUID IID_IStoreContextStatics = {0x9c06ee5f,0x15c0,0x4e72,{0x93,0x30,0xd6,0x19,0x1c,0xeb,0xd1,0x9c}};
static const GUID IID_IStoreContext = {0xac98b6be,0xf4fd,0x4912,{0xba,0xbd,0x50,0x35,0xe5,0xe8,0xbc,0xab}};
static const GUID IID_IStoreAppLicense = {0xf389f9de,0x73c0,0x45ce,{0x9b,0xab,0xb2,0xfe,0x3e,0x5e,0xaf,0xd3}};
static const GUID IID_IStoreAppLicense2 = {0xb4666e91,0x4443,0x40b3,{0x99,0x3f,0x28,0x90,0x44,0x35,0xbd,0xc6}};
// IAsyncOperation<StoreAppLicense> (pinterface IID)
static const GUID IID_IAsyncOp_License = {0x0dcda4e7,0x4a19,0x5545,{0xbc,0x6c,0x0f,0x4c,0xa8,0xc0,0x86,0x81}};

// ---------------------------------------------------------------------------
// Generic object: up to 4 interfaces, each a separate vtable pointer.
typedef struct Obj Obj;
typedef struct Itf { void **vtbl; Obj *owner; } Itf;
struct Obj {
    LONG ref;
    const char *name;
    int n;
    const GUID *iids[4];
    Itf itf[4];
};

static HRESULT WINAPI Unk_QI(Itf *t, REFIID iid, void **out) {
    Obj *o = t->owner;
    if (IsEqualGUID(iid, &IID_IUnknown_) || IsEqualGUID(iid, &IID_IInspectable_) ||
        IsEqualGUID(iid, &IID_IAgileObject_)) {
        *out = t; InterlockedIncrement(&o->ref); return S_OK;
    }
    for (int i = 0; i < o->n; i++)
        if (IsEqualGUID(iid, o->iids[i])) {
            *out = &o->itf[i]; InterlockedIncrement(&o->ref); return S_OK;
        }
    // Parameterised IIDs (IAsyncOperation<T>) and IIDs we may have wrong:
    // answer with the primary interface, but never for marshalling/COM
    // infrastructure IIDs (0000xxxx-0000-0000-c000-000000000046).
    char s[64]; guidstr(iid, s);
    static const BYTE ole[8] = {0xc0,0,0,0,0,0,0,0x46};
    if (iid->Data2 == 0 && iid->Data3 == 0 && !memcmp(iid->Data4, ole, 8)) {
        logf_("%s: no interface %s", o->name, s);
        *out = NULL; return E_NOINTERFACE;
    }
    logf_("%s: QI %s -> primary", o->name, s);
    *out = &o->itf[0]; InterlockedIncrement(&o->ref); return S_OK;
}
static ULONG WINAPI Unk_AddRef(Itf *t) { return InterlockedIncrement(&t->owner->ref); }
static ULONG WINAPI Unk_Release(Itf *t) {
    ULONG r = InterlockedDecrement(&t->owner->ref);
    return r; // objects are tiny and few; leak deliberately rather than risk a use-after-free
}
static HRESULT WINAPI Insp_GetIids(Itf *t, ULONG *n, GUID **iids) { *n = 0; *iids = NULL; return S_OK; }
static HRESULT WINAPI Insp_GetRuntimeClassName(Itf *t, void **name) { *name = NULL; return S_OK; }
static HRESULT WINAPI Insp_GetTrustLevel(Itf *t, int *lvl) { *lvl = 0; return S_OK; }

// Fallback slots for anything not implemented: log, fail softly.
#define UNIMPL(n) static HRESULT WINAPI unimpl##n(Itf *t) { \
    logf_("%s: unimplemented slot %d", t->owner->name, n); return E_NOTIMPL_; }
UNIMPL(6)UNIMPL(7)UNIMPL(8)UNIMPL(9)UNIMPL(10)UNIMPL(11)UNIMPL(12)UNIMPL(13)UNIMPL(14)UNIMPL(15)
UNIMPL(16)UNIMPL(17)UNIMPL(18)UNIMPL(19)UNIMPL(20)UNIMPL(21)UNIMPL(22)UNIMPL(23)UNIMPL(24)UNIMPL(25)
UNIMPL(26)UNIMPL(27)UNIMPL(28)UNIMPL(29)UNIMPL(30)UNIMPL(31)

#define NSLOTS 32
static void fill(void **v) {
    void *u[] = {unimpl6,unimpl7,unimpl8,unimpl9,unimpl10,unimpl11,unimpl12,unimpl13,unimpl14,unimpl15,
                 unimpl16,unimpl17,unimpl18,unimpl19,unimpl20,unimpl21,unimpl22,unimpl23,unimpl24,unimpl25,
                 unimpl26,unimpl27,unimpl28,unimpl29,unimpl30,unimpl31};
    v[0] = Unk_QI; v[1] = Unk_AddRef; v[2] = Unk_Release;
    v[3] = Insp_GetIids; v[4] = Insp_GetRuntimeClassName; v[5] = Insp_GetTrustLevel;
    for (int i = 6; i < NSLOTS; i++) v[i] = u[i - 6];
}

static Obj *mk(const char *name) {
    Obj *o = calloc(1, sizeof *o); o->ref = 1; o->name = name; return o;
}
static void add(Obj *o, const GUID *iid, void **vtbl) {
    o->iids[o->n] = iid; o->itf[o->n].vtbl = vtbl; o->itf[o->n].owner = o; o->n++;
}
#define ITF(o, i) ((void *)&(o)->itf[i])

// ---------------------------------------------------------------------------
// StoreAppLicense: active, full (non-trial), never expires.
static HRESULT WINAPI Lic_get_SkuStoreId(Itf *t, void **s) { *s = NULL; logf_("license.SkuStoreId"); return S_OK; }
static HRESULT WINAPI Lic_get_IsActive(Itf *t, boolean *v) { *v = TRUE; logf_("license.IsActive -> true"); return S_OK; }
static HRESULT WINAPI Lic_get_IsTrial(Itf *t, boolean *v) { *v = FALSE; logf_("license.IsTrial -> false"); return S_OK; }
static HRESULT WINAPI Lic_get_ExpirationDate(Itf *t, INT64 *v) { *v = 0x7fffffffffffffffLL; logf_("license.ExpirationDate"); return S_OK; }
static HRESULT WINAPI Lic_get_ExtendedJsonData(Itf *t, void **s) { *s = NULL; logf_("license.ExtendedJsonData"); return S_OK; }
static HRESULT WINAPI Lic_get_TrialTimeRemaining(Itf *t, INT64 *v) { *v = 0; logf_("license.TrialTimeRemaining"); return S_OK; }
static HRESULT WINAPI Lic_get_IsTrialOwnedByThisUser(Itf *t, boolean *v) { *v = FALSE; return S_OK; }
static HRESULT WINAPI Lic_get_TrialUniqueId(Itf *t, void **s) { *s = NULL; return S_OK; }
static HRESULT WINAPI Lic2_get_IsDiscLicense(Itf *t, boolean *v) { *v = FALSE; return S_OK; }

static void *lic_vt[NSLOTS], *lic2_vt[NSLOTS];

static Obj *new_license(void) {
    Obj *o = mk("StoreAppLicense");
    add(o, &IID_IStoreAppLicense, lic_vt);
    add(o, &IID_IStoreAppLicense2, lic2_vt);
    return o;
}

// ---------------------------------------------------------------------------
// Completed IAsyncOperation<T> + IAsyncInfo.
typedef struct { void **vtbl; } Handler; // AsyncOperationCompletedHandler<T>: Invoke at slot 3

static HRESULT WINAPI Op_put_Completed(Itf *t, Handler *h) {
    logf_("%s.Completed set; invoking", t->owner->name);
    if (h) {
        HRESULT (WINAPI *invoke)(Handler *, void *, int) = h->vtbl[3];
        invoke(h, ITF(t->owner, 0), 1 /* AsyncStatus::Completed */);
    }
    return S_OK;
}
static HRESULT WINAPI Op_get_Completed(Itf *t, void **h) { *h = NULL; return S_OK; }
static HRESULT WINAPI Op_GetResults(Itf *t, void **out) {
    Obj *res = *(Obj **)((char *)t->owner + sizeof(Obj)); // stored right after Obj
    logf_("%s.GetResults this=%p out=%p res=%p", t->owner->name, t, out, ITF(res,0));
    InterlockedIncrement(&res->ref);
    *out = ITF(res, 0);
    return S_OK;
}
static HRESULT WINAPI Info_get_Id(Itf *t, UINT32 *id) { *id = 1; return S_OK; }
static HRESULT WINAPI Info_get_Status(Itf *t, int *s) { *s = 1; return S_OK; }
static HRESULT WINAPI Info_get_ErrorCode(Itf *t, HRESULT *e) { *e = S_OK; return S_OK; }
static HRESULT WINAPI Info_Cancel(Itf *t) { return S_OK; }
static HRESULT WINAPI Info_Close(Itf *t) { return S_OK; }

static void *op_vt[NSLOTS], *info_vt[NSLOTS];

static Obj *new_completed_op(const char *name, const GUID *iid, Obj *result) {
    Obj *o = calloc(1, sizeof(Obj) + sizeof(Obj *));
    o->ref = 1; o->name = name;
    *(Obj **)((char *)o + sizeof(Obj)) = result;
    add(o, iid, op_vt);
    add(o, &IID_IAsyncInfo_, info_vt);
    return o;
}

// ---------------------------------------------------------------------------
// StoreContext
static HRESULT WINAPI Ctx_GetAppLicenseAsync(Itf *t, void **op) {
    logf_("StoreContext.GetAppLicenseAsync");
    *op = ITF(new_completed_op("GetAppLicenseAsync", &IID_IAsyncOp_License, new_license()), 0);
    return S_OK;
}
static HRESULT WINAPI Ctx_get_User(Itf *t, void **u) { *u = NULL; logf_("StoreContext.User"); return S_OK; }
static HRESULT WINAPI Ctx_add_OfflineLicensesChanged(Itf *t, void *h, INT64 *tok) { *tok = 1; return S_OK; }
static HRESULT WINAPI Ctx_remove_OfflineLicensesChanged(Itf *t, INT64 tok) { return S_OK; }

static void *ctx_vt[NSLOTS];

static HRESULT WINAPI Statics_GetDefault(Itf *t, void **out) {
    logf_("StoreContext.GetDefault");
    Obj *o = mk("StoreContext");
    add(o, &IID_IStoreContext, ctx_vt);
    *out = ITF(o, 0);
    return S_OK;
}
static HRESULT WINAPI Statics_GetForUser(Itf *t, void *user, void **out) { return Statics_GetDefault(t, out); }
static HRESULT WINAPI Fac_ActivateInstance(Itf *t, void **out) { *out = NULL; return E_NOTIMPL_; }

static void *statics_vt[NSLOTS], *fac_vt[NSLOTS];

static void init_vtables(void) {
    static LONG done;
    if (InterlockedExchange(&done, 1)) return;
    void **all[] = {lic_vt, lic2_vt, op_vt, info_vt, ctx_vt, statics_vt, fac_vt};
    for (unsigned i = 0; i < sizeof all / sizeof *all; i++) fill(all[i]);
    lic_vt[6] = Lic_get_SkuStoreId; lic_vt[7] = Lic_get_IsActive; lic_vt[8] = Lic_get_IsTrial;
    lic_vt[9] = Lic_get_ExpirationDate; lic_vt[10] = Lic_get_ExtendedJsonData;
    /* 11 AddOnLicenses: left unimplemented (logged) */
    lic_vt[12] = Lic_get_TrialTimeRemaining; lic_vt[13] = Lic_get_IsTrialOwnedByThisUser;
    lic_vt[14] = Lic_get_TrialUniqueId;
    lic2_vt[6] = Lic2_get_IsDiscLicense;
    op_vt[6] = Op_put_Completed; op_vt[7] = Op_get_Completed; op_vt[8] = Op_GetResults;
    info_vt[6] = Info_get_Id; info_vt[7] = Info_get_Status; info_vt[8] = Info_get_ErrorCode;
    info_vt[9] = Info_Cancel; info_vt[10] = Info_Close;
    ctx_vt[6] = Ctx_get_User; ctx_vt[7] = Ctx_add_OfflineLicensesChanged;
    ctx_vt[8] = Ctx_remove_OfflineLicensesChanged; ctx_vt[11] = Ctx_GetAppLicenseAsync;
    statics_vt[6] = Statics_GetDefault; statics_vt[7] = Statics_GetForUser;
    fac_vt[6] = Fac_ActivateInstance;
}

__declspec(dllexport) HRESULT WINAPI DllGetActivationFactory(void *classid, void **out) {
    init_vtables();
    logf_("DllGetActivationFactory");
    Obj *o = mk("StoreContextFactory");
    add(o, &IID_IActivationFactory_, fac_vt);
    add(o, &IID_IStoreContextStatics, statics_vt);
    *out = ITF(o, 0);
    return S_OK;
}
