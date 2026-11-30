/* libusb0.dll for the game's ANT_DLL.dll, inside the Wine prefix.
 *
 * ANT_DLL drives a Garmin/Dynastream ANT USB stick through libusb-win32
 * (libusb0.dll), whose kernel driver does not exist under Wine.  On Linux the
 * kernel already exposes the stick as a serial device (usb_serial_simple,
 * /dev/ttyUSB*), and the bytes on its bulk endpoints -- 0x01 out, 0x81 in --
 * are the plain ANT serial protocol.  So this library presents exactly one
 * USB device to ANT_DLL and turns its bulk/interrupt transfers into reads and
 * writes on that serial device.
 *
 * The stick is found as Z:\dev\serial\by-id\*Dynastream*, so no COM port has
 * to be configured.  ANT_SERIAL_PORT overrides it with any Windows path
 * (\\.\COM5, Z:\dev\ttyUSB1).
 *
 * Only kernel32 is imported and there is no C runtime, so the DLL works in any
 * prefix.  Struct layouts follow libusb-win32's usb.h, which packs them all
 * to one byte.  Return values follow libusb-win32 too: -116 (ETIMEDOUT) is
 * what ANT_DLL's receive loop expects when nothing arrived in time. */
#include <stddef.h>

typedef void *HANDLE;
typedef unsigned long DWORD;
typedef int BOOL;
typedef unsigned char BYTE;
typedef unsigned short WORD;
typedef struct { void *Internal, *InternalHigh; DWORD Offset, OffsetHigh; HANDLE hEvent; } OVERLAPPED;
typedef struct { DWORD ReadIntervalTimeout, ReadTotalTimeoutMultiplier, ReadTotalTimeoutConstant,
                 WriteTotalTimeoutMultiplier, WriteTotalTimeoutConstant; } COMMTIMEOUTS;
typedef struct { DWORD DCBlength, BaudRate, flags; WORD wReserved, XonLim, XoffLim;
                 BYTE ByteSize, Parity, StopBits; char XonChar, XoffChar, ErrorChar, EofChar, EvtChar;
                 WORD wReserved1; } DCB;
typedef struct { DWORD dwFileAttributes; DWORD ftCreation[2], ftAccess[2], ftWrite[2];
                 DWORD nFileSizeHigh, nFileSizeLow, dwReserved0, dwReserved1;
                 char cFileName[260]; char cAlternateFileName[14]; } WIN32_FIND_DATAA;
typedef struct { void *DebugInfo; long LockCount, RecursionCount; HANDLE OwningThread, LockSemaphore;
                 size_t SpinCount; } CRITICAL_SECTION;

#define IMP __declspec(dllimport) __stdcall
IMP HANDLE CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
IMP BOOL CloseHandle(HANDLE);
IMP BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, OVERLAPPED *);
IMP BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, OVERLAPPED *);
IMP BOOL GetOverlappedResult(HANDLE, OVERLAPPED *, DWORD *, BOOL);
IMP BOOL CancelIoEx(HANDLE, OVERLAPPED *);
IMP HANDLE CreateEventA(void *, BOOL, BOOL, const char *);
IMP DWORD WaitForSingleObject(HANDLE, DWORD);
IMP DWORD GetLastError(void);
IMP void SetLastError(DWORD);
IMP BOOL SetCommTimeouts(HANDLE, COMMTIMEOUTS *);
IMP BOOL GetCommState(HANDLE, DCB *);
IMP BOOL SetCommState(HANDLE, DCB *);
IMP BOOL PurgeComm(HANDLE, DWORD);
IMP HANDLE GetProcessHeap(void);
IMP void *HeapAlloc(HANDLE, DWORD, size_t);
IMP BOOL HeapFree(HANDLE, DWORD, void *);
IMP DWORD GetEnvironmentVariableA(const char *, char *, DWORD);
IMP HANDLE FindFirstFileA(const char *, WIN32_FIND_DATAA *);
IMP BOOL FindClose(HANDLE);
IMP void InitializeCriticalSection(CRITICAL_SECTION *);
IMP void EnterCriticalSection(CRITICAL_SECTION *);
IMP void LeaveCriticalSection(CRITICAL_SECTION *);

#define INVALID_HANDLE_VALUE ((HANDLE)(long long)-1)
#define ERROR_IO_PENDING 997
#define WAIT_OBJECT_0 0
#define INFINITE 0xFFFFFFFF
#define ETIMEDOUT_ (-116)
#define EIO_ (-5)
#define ENOMEM_ (-12)
#define ENODEV_ (-19)
#define EINVAL_ (-22)

/* No CRT, but the compiler may still emit calls to these. */
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

#pragma pack(push, 1)
struct usb_endpoint_descriptor { BYTE bLength, bDescriptorType, bEndpointAddress, bmAttributes; WORD wMaxPacketSize;
  BYTE bInterval, bRefresh, bSynchAddress; unsigned char *extra; int extralen; };
struct usb_interface_descriptor { BYTE bLength, bDescriptorType, bInterfaceNumber, bAlternateSetting, bNumEndpoints,
  bInterfaceClass, bInterfaceSubClass, bInterfaceProtocol, iInterface; struct usb_endpoint_descriptor *endpoint;
  unsigned char *extra; int extralen; };
struct usb_interface { struct usb_interface_descriptor *altsetting; int num_altsetting; };
struct usb_config_descriptor { BYTE bLength, bDescriptorType; WORD wTotalLength; BYTE bNumInterfaces,
  bConfigurationValue, iConfiguration, bmAttributes, MaxPower; struct usb_interface *interface;
  unsigned char *extra; int extralen; };
struct usb_device_descriptor { BYTE bLength, bDescriptorType; WORD bcdUSB; BYTE bDeviceClass, bDeviceSubClass,
  bDeviceProtocol, bMaxPacketSize0; WORD idVendor, idProduct, bcdDevice; BYTE iManufacturer, iProduct,
  iSerialNumber, bNumConfigurations; };
struct usb_bus;
struct usb_device { struct usb_device *next, *prev; char filename[512]; struct usb_bus *bus;
  struct usb_device_descriptor descriptor; struct usb_config_descriptor *config; void *dev;
  BYTE devnum, num_children; struct usb_device **children; };
struct usb_bus { struct usb_bus *next, *prev; char dirname[512]; struct usb_device *devices;
  unsigned long location; struct usb_device *root_dev; };
#pragma pack(pop)

/* Every transfer in flight -- an async read, a usb_bulk_read, a write -- is an
 * async_ctx linked into its device's list, with an event of its own.  That is
 * what lets usb_close finish them all before it closes the port: nothing the
 * kernel is still writing into outlives the call that owns it.  The device
 * itself is freed only once usb_close and every context have let go of it, so
 * a context freed after usb_close (which ANT_DLL is free to do) still finds
 * it.  One lock covers the lists, the counts and the log; nobody waits on a
 * transfer while holding it, except to collect one that was just cancelled. */
typedef struct async_ctx async_ctx;
typedef struct { HANDLE h; async_ctx *ctxs; int refs, closed; } usb_dev_handle;
struct async_ctx { usb_dev_handle *d; async_ctx *next; OVERLAPPED ov; HANDLE ev;
                   char *buf; int size, pending, write; };

static CRITICAL_SECTION lock;

static struct usb_endpoint_descriptor eps[2] = {
  { 7, 5, 0x81, 2, 64, 0, 0, 0, 0, 0 },
  { 7, 5, 0x01, 2, 64, 0, 0, 0, 0, 0 } };
static struct usb_interface_descriptor alt = { 9, 4, 0, 0, 2, 0xff, 0, 0, 0, eps, 0, 0 };
static struct usb_interface iface = { &alt, 1 };
static struct usb_config_descriptor cfg = { 9, 2, 32, 1, 1, 0, 0x80, 50, &iface, 0, 0 };
static struct usb_bus bus;
static struct usb_device dev;
static char port[300];

/* An environment variable into buf: 1 if it is set and fits, 0 if it is not
 * set, -1 if it is too long -- then Windows returns the size it would need and
 * leaves buf as it was, which is not a value to use. */
static int env(const char *name, char *buf, DWORD size) {
  DWORD n = GetEnvironmentVariableA(name, buf, size);
  if (n == 0 || n >= size) { buf[0] = 0; return n ? -1 : 0; }
  return 1;
}

/* ---------------------------------------------------------------- logging
 * One line per open, close and failure, appended to the session log the
 * Bluetooth shim already writes (MYWHOOSH_SHIM_LOG, a Unix path).  Never per
 * message: the stick talks several times a second for the whole ride. */
static HANDLE logh;
static void say(const char *msg, long v) {
  EnterCriticalSection(&lock);
  if (!logh) {
    char path[300] = "Z:";
    logh = env("MYWHOOSH_SHIM_LOG", path + 2, sizeof path - 2) > 0
         ? CreateFileA(path, 4 /* FILE_APPEND_DATA */, 3, 0, 4 /* OPEN_ALWAYS */, 0x80, 0)
         : INVALID_HANDLE_VALUE;
  }
  if (logh != INVALID_HANDLE_VALUE) {
    char b[400]; int i = 0;
    const char *pre = "[antbridge] ";
    while (*pre) b[i++] = *pre++;
    for (const char *q = msg; *q && i < 370; q++) b[i++] = *q;
    if (v) {
      char num[16]; int k = 0; unsigned long u = v < 0 ? (unsigned long)-v : (unsigned long)v;
      b[i++] = ' '; if (v < 0) b[i++] = '-';
      do { num[k++] = (char)('0' + u % 10); u /= 10; } while (u);
      while (k) b[i++] = num[--k];
    }
    b[i++] = '\n';
    DWORD w; WriteFile(logh, b, (DWORD)i, &w, 0);
  }
  LeaveCriticalSection(&lock);
}

/* ------------------------------------------------------------- the device */
static int find_port(void) {
  static int warned;
  int set = env("ANT_SERIAL_PORT", port, sizeof port);
  if (set < 0) {
    if (!warned++) say("ANT_SERIAL_PORT is longer than this bridge accepts, characters:", (long)sizeof port - 1);
    return 0;
  }
  if (set) {
    /* A path names a stick that may not be plugged in; \\.\COM5 has no
     * attributes to ask for, so it is taken at its word. */
    if (port[0] == '\\' && port[1] == '\\' && port[2] == '.' && port[3] == '\\') return 1;
    WIN32_FIND_DATAA fd;
    HANDLE f = FindFirstFileA(port, &fd);
    if (f == INVALID_HANDLE_VALUE) return 0;
    FindClose(f);
    return 1;
  }
  WIN32_FIND_DATAA fd;
  HANDLE f = FindFirstFileA("Z:\\dev\\serial\\by-id\\*Dynastream*", &fd);
  if (f == INVALID_HANDLE_VALUE) return 0;
  FindClose(f);
  const char *dir = "Z:\\dev\\serial\\by-id\\";
  int i = 0;
  while (*dir) port[i++] = *dir++;
  for (const char *q = fd.cFileName; *q && i < (int)sizeof port - 1; q++) port[i++] = *q;
  port[i] = 0;
  return 1;
}

static HANDLE open_port(void) {
  /* GENERIC_READ|GENERIC_WRITE, OPEN_EXISTING, FILE_FLAG_OVERLAPPED */
  return CreateFileA(port, 0xC0000000, 0, 0, 3, 0x40000000, 0);
}

__declspec(dllexport) void usb_init(void) {
  memset(&dev, 0, sizeof dev);
  memset(&bus, 0, sizeof bus);
  dev.bus = &bus;
  /* ANTUSB-m.  ANT_DLL treats every Dynastream PID the same once it is open. */
  dev.descriptor = (struct usb_device_descriptor){ 18, 1, 0x0200, 0, 0, 0, 32, 0x0fcf, 0x1009, 0x0100, 1, 2, 3, 1 };
  dev.config = &cfg;
  dev.devnum = 1;
  memcpy(dev.filename, "ant-serial", 11);
  memcpy(bus.dirname, "antbridge", 10);
}
__declspec(dllexport) void usb_set_debug(int level) { (void)level; }
__declspec(dllexport) int usb_find_busses(void) { return 1; }
__declspec(dllexport) int usb_find_devices(void) {
  bus.devices = 0;
  if (!find_port()) return 0;  /* no stick plugged in: the game shows ANT+ as unavailable */
  bus.devices = &dev;
  return 1;
}
__declspec(dllexport) struct usb_bus *usb_get_busses(void) { return &bus; }

/* --------------------------------------------------------- transfers
 * All of these run under the lock. */
static void release(usb_dev_handle *u) {
  if (--u->refs == 0) HeapFree(GetProcessHeap(), 0, u);
}
/* Cancel a transfer and wait until Windows is done with its OVERLAPPED and
 * buffer.  Only while the port is open: usb_close collects them all itself. */
static void cancel_locked(async_ctx *c) {
  DWORD n;
  if (!c->pending || c->d->closed) return;
  CancelIoEx(c->d->h, &c->ov);
  GetOverlappedResult(c->d->h, &c->ov, &n, 1);
  c->pending = 0;
}
static int start_io(async_ctx *c) {
  if (c->d->closed) return ENODEV_;
  memset(&c->ov, 0, sizeof c->ov); c->ov.hEvent = c->ev;
  DWORD n = 0;
  c->pending = 1;
  BOOL done = c->write ? WriteFile(c->d->h, c->buf, (DWORD)c->size, &n, &c->ov)
                       : ReadFile(c->d->h, c->buf, (DWORD)c->size, &n, &c->ov);
  if (done) return 0; /* done already; the event is set */
  DWORD err = GetLastError();
  if (err != ERROR_IO_PENDING) {
    c->pending = 0;
    say(c->write ? "write failed, Windows error" : "read failed, Windows error", (long)err);
    return EIO_;
  }
  return 0;
}

/* Give a context its event and hang it on its device; and take it off again. */
static int attach(async_ctx *c, usb_dev_handle *u) {
  HANDLE ev = CreateEventA(0, 1, 0, 0);
  if (!ev) { say("CreateEvent failed, Windows error", (long)GetLastError()); return ENOMEM_; }
  EnterCriticalSection(&lock);
  if (u->closed) { LeaveCriticalSection(&lock); CloseHandle(ev); return ENODEV_; }
  c->d = u; c->ev = ev;
  c->next = u->ctxs; u->ctxs = c;
  u->refs++;
  LeaveCriticalSection(&lock);
  return 0;
}
static void detach(async_ctx *c) {
  EnterCriticalSection(&lock);
  cancel_locked(c);
  for (async_ctx **p = &c->d->ctxs; *p; p = &(*p)->next)
    if (*p == c) { *p = c->next; break; }
  release(c->d);
  LeaveCriticalSection(&lock);
  CloseHandle(c->ev);
}

/* Wait up to `timeout` ms for a transfer.  With cancel=0 a transfer that timed
 * out stays pending, for the next reap to collect. */
static int reap(async_ctx *c, int timeout, int cancel) {
  DWORD n = 0;
  SetLastError(0); /* ANT_DLL reads GetLastError()==995 after -116 as "the OS slept, reset the stick" */
  if (!c->pending) return c->d->closed ? ENODEV_ : EIO_;
  if (WaitForSingleObject(c->ov.hEvent, timeout > 0 ? (DWORD)timeout : INFINITE) != WAIT_OBJECT_0) {
    if (cancel) { EnterCriticalSection(&lock); cancel_locked(c); LeaveCriticalSection(&lock); }
    SetLastError(0);
    return c->d->closed ? ENODEV_ : ETIMEDOUT_;
  }
  EnterCriticalSection(&lock);
  int r;
  if (!c->pending) r = c->d->closed ? ENODEV_ : EIO_;  /* usb_close collected it meanwhile */
  else {
    c->pending = 0;
    if (!GetOverlappedResult(c->d->h, &c->ov, &n, 0)) r = EIO_;
    else if (n) r = (int)n;
    else { if (!cancel) start_io(c); r = ETIMEDOUT_; }
  }
  LeaveCriticalSection(&lock);
  if (r == ETIMEDOUT_) SetLastError(0);
  return r;
}

/* One transfer from start to finish, on a context that lives on the stack. */
static int transfer(usb_dev_handle *u, char *bytes, int size, int timeout, int write) {
  if (!u) return ENODEV_;
  if (!bytes || size < 0) return EINVAL_;
  if (!size) return 0;
  async_ctx c; memset(&c, 0, sizeof c);
  c.buf = bytes; c.size = size; c.write = write;
  int r = attach(&c, u);
  if (r) return r;
  EnterCriticalSection(&lock); r = start_io(&c); LeaveCriticalSection(&lock);
  if (!r) r = reap(&c, timeout, 1);
  detach(&c);
  return r;
}

/* -------------------------------------------------------------- open, close */
__declspec(dllexport) usb_dev_handle *usb_open(struct usb_device *d) {
  (void)d;
  HANDLE h = open_port();
  if (h == INVALID_HANDLE_VALUE) {
    /* 5 is ERROR_ACCESS_DENIED: the udev rule in TROUBLESHOOTING.md is missing */
    say("cannot open the ANT stick, Windows error", (long)GetLastError());
    return 0;
  }
  DCB dcb; memset(&dcb, 0, sizeof dcb); dcb.DCBlength = sizeof dcb;
  GetCommState(h, &dcb);
  dcb.BaudRate = 115200; dcb.ByteSize = 8; dcb.Parity = 0; dcb.StopBits = 0;
  dcb.flags = 1; /* fBinary only: no flow control */
  SetCommState(h, &dcb);
  /* Wait for the first byte, return after a 10 ms gap; reap() enforces the
   * caller's timeout.  Wine never completes an overlapped read under the
   * usual MAXDWORD/MAXDWORD/constant "return what is there" setting. */
  COMMTIMEOUTS t = { 10, 0, 0, 0, 3000 };
  SetCommTimeouts(h, &t);
  PurgeComm(h, 0x000F);
  usb_dev_handle *u = HeapAlloc(GetProcessHeap(), 8 /* HEAP_ZERO_MEMORY */, sizeof *u);
  if (!u) { CloseHandle(h); return 0; }
  u->h = h;
  u->refs = 1;
  say(port, 0);
  return u;
}
/* Finishes every transfer still in flight, then closes the port at once, so
 * the stick can be opened again even while ANT_DLL still holds contexts.
 * Those now answer ENODEV, and usb_free_async releases the device. */
__declspec(dllexport) int usb_close(usb_dev_handle *u) {
  if (!u) return EINVAL_;
  EnterCriticalSection(&lock);
  if (!u->closed) {
    for (async_ctx *c = u->ctxs; c; c = c->next) cancel_locked(c);
    u->closed = 1;
    CloseHandle(u->h);
    u->h = INVALID_HANDLE_VALUE;
    say("closed the ANT stick", 0);
    release(u);
  }
  LeaveCriticalSection(&lock);
  return 0;
}
__declspec(dllexport) struct usb_device *usb_device(usb_dev_handle *u) { (void)u; return &dev; }

__declspec(dllexport) int usb_get_string_simple(usb_dev_handle *u, int index, char *buf, size_t len) {
  (void)u;
  const char *s = index == 1 ? "Dynastream Innovations" : index == 2 ? "ANT USB-m Stick" : index == 3 ? "1" : 0;
  if (!s || !buf || !len) return EINVAL_;
  size_t n = 0;
  while (s[n] && n + 1 < len) { buf[n] = s[n]; n++; }
  buf[n] = 0;
  return (int)n;
}
__declspec(dllexport) int usb_get_string(usb_dev_handle *u, int index, int langid, char *buf, size_t len) {
  (void)langid; return usb_get_string_simple(u, index, buf, len);
}

/* USB housekeeping has no serial equivalent; ANT_DLL only checks for 0. */
__declspec(dllexport) int usb_set_configuration(usb_dev_handle *u, int c) { (void)u; (void)c; return 0; }
__declspec(dllexport) int usb_claim_interface(usb_dev_handle *u, int i) { (void)u; (void)i; return 0; }
__declspec(dllexport) int usb_release_interface(usb_dev_handle *u, int i) { (void)u; (void)i; return 0; }
__declspec(dllexport) int usb_set_altinterface(usb_dev_handle *u, int a) { (void)u; (void)a; return 0; }
__declspec(dllexport) int usb_clear_halt(usb_dev_handle *u, unsigned int ep) { (void)u; (void)ep; return 0; }
__declspec(dllexport) int usb_resetep(usb_dev_handle *u, unsigned int ep) { (void)u; (void)ep; return 0; }
__declspec(dllexport) int usb_reset(usb_dev_handle *u) {
  if (!u) return EINVAL_;
  EnterCriticalSection(&lock);
  if (!u->closed) PurgeComm(u->h, 0x000F);
  LeaveCriticalSection(&lock);
  return 0;
}
/* Not called by ANT_DLL; an IN request reads back zeros rather than garbage. */
__declspec(dllexport) int usb_control_msg(usb_dev_handle *u, int rt, int r, int v, int i, char *b, int s, int t) {
  (void)u; (void)r; (void)v; (void)i; (void)t;
  if ((rt & 0x80) && b && s > 0) memset(b, 0, (size_t)s);
  return s;
}

/* ---------------------------------------------------------------- writes */
__declspec(dllexport) int usb_interrupt_write(usb_dev_handle *u, int ep, char *b, int s, int t) { (void)ep; return transfer(u, b, s, t, 1); }
__declspec(dllexport) int usb_bulk_write(usb_dev_handle *u, int ep, char *b, int s, int t) { (void)ep; return transfer(u, b, s, t, 1); }

/* ----------------------------------------------------------------- reads
 * ANT_DLL submits one read and reaps it with a 1 s timeout, again and again
 * without resubmitting until data came back -- so a read that timed out stays
 * pending ("nocancel"), exactly as libusb-win32 does it. */
__declspec(dllexport) int usb_bulk_setup_async(usb_dev_handle *u, void **context, unsigned char ep) {
  (void)ep;
  if (!context) return EINVAL_;
  *context = 0;
  if (!u) return ENODEV_;
  async_ctx *c = HeapAlloc(GetProcessHeap(), 8, sizeof *c);
  if (!c) return ENOMEM_;
  int r = attach(c, u);
  if (r) { HeapFree(GetProcessHeap(), 0, c); return r; }
  *context = c;
  return 0;
}
__declspec(dllexport) int usb_interrupt_setup_async(usb_dev_handle *u, void **context, unsigned char ep) { return usb_bulk_setup_async(u, context, ep); }
__declspec(dllexport) int usb_submit_async(void *context, char *bytes, int size) {
  async_ctx *c = context;
  if (!c || !bytes || size <= 0) return EINVAL_;
  EnterCriticalSection(&lock);
  cancel_locked(c); /* one OVERLAPPED per context: a second submit replaces the first */
  c->buf = bytes; c->size = size;
  int r = start_io(c);
  LeaveCriticalSection(&lock);
  return r;
}
__declspec(dllexport) int usb_reap_async_nocancel(void *context, int timeout) { return context ? reap(context, timeout, 0) : EINVAL_; }
__declspec(dllexport) int usb_reap_async(void *context, int timeout) { return context ? reap(context, timeout, 1) : EINVAL_; }
__declspec(dllexport) int usb_cancel_async(void *context) {
  if (!context) return EINVAL_;
  EnterCriticalSection(&lock); cancel_locked(context); LeaveCriticalSection(&lock);
  return 0;
}
__declspec(dllexport) int usb_free_async(void **context) {
  if (!context || !*context) return EINVAL_;
  async_ctx *c = *context;
  detach(c);
  HeapFree(GetProcessHeap(), 0, c);
  *context = 0;
  return 0;
}
__declspec(dllexport) int usb_bulk_read(usb_dev_handle *u, int ep, char *bytes, int size, int timeout) {
  (void)ep; return transfer(u, bytes, size, timeout, 0);
}
__declspec(dllexport) int usb_interrupt_read(usb_dev_handle *u, int ep, char *b, int s, int t) { return usb_bulk_read(u, ep, b, s, t); }

BOOL __stdcall DllMain(HANDLE inst, DWORD reason, void *res) {
  (void)inst; (void)res;
  if (reason == 1 /* DLL_PROCESS_ATTACH */) InitializeCriticalSection(&lock);
  return 1;
}
