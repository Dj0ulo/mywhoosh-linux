/* anttest.exe: drives libusb0.dll the way ANT_DLL does, against a pty pair
 * instead of a stick.  test.sh builds it and runs it under Wine.
 *
 * ANT_SERIAL_PORT is the bridge's end of the pair, ANT_TEST_PEER the end this
 * program plays the stick on.  Prints one line per check and exits non-zero
 * if any failed.  No C runtime, like the bridge itself. */
#include <stddef.h>

typedef void *HANDLE;
typedef unsigned long DWORD;
typedef int BOOL;

#define IMP __declspec(dllimport) __stdcall
IMP HANDLE LoadLibraryA(const char *);
IMP void *GetProcAddress(HANDLE, const char *);
IMP HANDLE GetStdHandle(DWORD);
IMP BOOL SetEnvironmentVariableA(const char *, const char *);
IMP DWORD GetEnvironmentVariableA(const char *, char *, DWORD);
IMP void ExitProcess(unsigned);

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

IMP HANDLE CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
IMP BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
IMP BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);

static HANDLE out;
static int failed;
static void print(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(out, s, n, &w, 0); }
static void num(long v) {
  char b[16]; int k = 0; unsigned long u = v < 0 ? (unsigned long)-v : (unsigned long)v;
  if (v < 0) print("-");
  do { b[k++] = (char)('0' + u % 10); u /= 10; } while (u);
  char r[17]; int i = 0; while (k) r[i++] = b[--k]; r[i] = 0; print(r);
}
static void check(const char *what, long got, long want) {
  print(got == want ? "ok    " : "FAIL  "); print(what);
  if (got != want) { print(": got "); num(got); print(", want "); num(want); failed = 1; }
  print("\n");
}
static int same(const char *a, const char *b, int n) { while (n--) if (*a++ != *b++) return 0; return 1; }

typedef void *ctx_t;
static HANDLE lib;
#define F(ret, name, args) static ret (*name) args;
F(void, usb_init, (void))
F(int, usb_find_busses, (void))
F(int, usb_find_devices, (void))
F(void *, usb_get_busses, (void))
F(void *, usb_open, (void *))
F(int, usb_close, (void *))
F(int, usb_get_string_simple, (void *, int, char *, size_t))
F(int, usb_interrupt_write, (void *, int, char *, int, int))
F(int, usb_bulk_read, (void *, int, char *, int, int))
F(int, usb_bulk_setup_async, (void *, ctx_t *, unsigned char))
F(int, usb_submit_async, (ctx_t, char *, int))
F(int, usb_reap_async_nocancel, (ctx_t, int))
F(int, usb_reap_async, (ctx_t, int))
F(int, usb_cancel_async, (ctx_t))
F(int, usb_free_async, (ctx_t *))
#define LOAD(name) if (!(*(void **)&name = GetProcAddress(lib, #name))) { print("missing " #name "\n"); ExitProcess(2); }

#define ETIMEDOUT (-116)
#define ENODEV (-19)

void __cdecl entry(void) {
  out = GetStdHandle((DWORD)-11);
  if (!(lib = LoadLibraryA("libusb0.dll"))) { print("cannot load libusb0.dll\n"); ExitProcess(2); }
  LOAD(usb_init) LOAD(usb_find_busses) LOAD(usb_find_devices) LOAD(usb_get_busses) LOAD(usb_open)
  LOAD(usb_close) LOAD(usb_get_string_simple) LOAD(usb_interrupt_write) LOAD(usb_bulk_read)
  LOAD(usb_bulk_setup_async) LOAD(usb_submit_async) LOAD(usb_reap_async_nocancel) LOAD(usb_reap_async)
  LOAD(usb_cancel_async) LOAD(usb_free_async)

  char port[300], peer_path[300], buf[64];
  GetEnvironmentVariableA("ANT_SERIAL_PORT", port, sizeof port);
  GetEnvironmentVariableA("ANT_TEST_PEER", peer_path, sizeof peer_path);
  /* GENERIC_READ|GENERIC_WRITE, OPEN_EXISTING, synchronous */
  HANDLE peer = CreateFileA(peer_path, 0xC0000000, 0, 0, 3, 0, 0);
  if (peer == (HANDLE)(long long)-1) { print("cannot open the peer pty\n"); ExitProcess(2); }
  DWORD n;

  /* Nothing a caller passes may crash the process. */
  ctx_t c = (ctx_t)1;
  check("submit on no context", usb_submit_async(0, buf, 4) < 0, 1);
  check("reap on no context", usb_reap_async(0, 1) < 0, 1);
  check("reap nocancel on no context", usb_reap_async_nocancel(0, 1) < 0, 1);
  check("cancel on no context", usb_cancel_async(0) < 0, 1);
  check("free on no pointer", usb_free_async(0) < 0, 1);
  c = 0; check("free on no context", usb_free_async(&c) < 0, 1);
  check("write on no device", usb_interrupt_write(0, 1, buf, 4, 10) < 0, 1);
  check("read on no device", usb_bulk_read(0, 0x81, buf, 4, 10) < 0, 1);
  c = (ctx_t)1;
  check("setup on no device", usb_bulk_setup_async(0, &c, 0x81) < 0, 1);
  check("setup on no device clears the context", c == 0, 1);
  check("string into no buffer", usb_get_string_simple(0, 1, 0, 10) < 0, 1);

  usb_init();
  usb_find_busses();

  /* ANT_SERIAL_PORT: a path that does not exist, then one too long to hold. */
  SetEnvironmentVariableA("ANT_SERIAL_PORT", "Z:\\nonexistent\\ttyANT");
  check("no device behind a missing ANT_SERIAL_PORT", usb_find_devices(), 0);
  char lng[400]; memset(lng, 'x', sizeof lng - 1); lng[0] = 'Z'; lng[1] = ':'; lng[sizeof lng - 1] = 0;
  SetEnvironmentVariableA("ANT_SERIAL_PORT", lng);
  check("no device behind a too-long ANT_SERIAL_PORT", usb_find_devices(), 0);
  SetEnvironmentVariableA("ANT_SERIAL_PORT", port);
  check("device behind ANT_SERIAL_PORT", usb_find_devices(), 1);

  void *u = usb_open(0);
  check("open", u != 0, 1);
  if (!u) ExitProcess(1);

  check("setup async", usb_bulk_setup_async(u, &c, 0x81), 0);

  memcpy(buf, "\xa4\x01\x4a", 3);
  check("write reaches the stick", usb_interrupt_write(u, 1, buf, 3, 500), 3);
  char got[8] = { 0 };
  ReadFile(peer, got, 3, &n, 0);
  check("... byte for byte", n == 3 && same(got, "\xa4\x01\x4a", 3), 1);

  check("submit", usb_submit_async(c, buf, sizeof buf), 0);
  check("reap with nothing sent times out", usb_reap_async_nocancel(c, 200), ETIMEDOUT);
  WriteFile(peer, "xyz", 3, &n, 0);
  check("the same read then gets the stick's bytes", usb_reap_async_nocancel(c, 1000), 3);
  check("... byte for byte", same(buf, "xyz", 3), 1);

  check("a blocking read with nothing sent times out", usb_bulk_read(u, 0x81, got, sizeof got, 100), ETIMEDOUT);

  /* ANT_DLL may close the device before it frees its contexts. */
  check("submit", usb_submit_async(c, buf, sizeof buf), 0);
  check("close with a read pending", usb_close(u), 0);
  check("reap after close", usb_reap_async_nocancel(c, 100), ENODEV);
  check("submit after close", usb_submit_async(c, buf, sizeof buf), ENODEV);
  check("cancel after close", usb_cancel_async(c), 0);
  check("free after close", usb_free_async(&c), 0);
  check("... clears the context", c == 0, 1);

  void *u2 = usb_open(0);
  check("open again after close", u2 != 0, 1);
  if (u2) {
    check("setup async", usb_bulk_setup_async(u2, &c, 0x81), 0);
    check("free before close", usb_free_async(&c), 0);
    check("close", usb_close(u2), 0);
  }

  print(failed ? "FAILED\n" : "all passed\n");
  ExitProcess(failed);
}
