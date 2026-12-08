/* antprobe.exe: the ANT+ bridge as the container gives it to the game.
 * ../container/test-ant.sh runs it in the image, with a pty pair standing in
 * for the stick: libusb0.dll found by name on WINEPATH, the stick found by the
 * bridge's own search of /dev/serial/by-id (ANT_SERIAL_PORT unset), and an ANT
 * reset and the stick's startup message through it.  The other end of the
 * pair is Z:\dev\antpeer.  Prints one line per check, exits non-zero if any
 * failed.  No C runtime, like the bridge. */
#include <stddef.h>
typedef void *HANDLE; typedef unsigned long DWORD; typedef int BOOL;
#define IMP __declspec(dllimport) __stdcall
IMP HANDLE LoadLibraryA(const char *); IMP void *GetProcAddress(HANDLE, const char *);
IMP HANDLE GetStdHandle(DWORD); IMP void ExitProcess(unsigned);
IMP DWORD GetEnvironmentVariableA(const char *, char *, DWORD);
IMP HANDLE CreateFileA(const char *, DWORD, DWORD, void *, DWORD, DWORD, HANDLE);
IMP BOOL ReadFile(HANDLE, void *, DWORD, DWORD *, void *);
IMP BOOL WriteFile(HANDLE, const void *, DWORD, DWORD *, void *);
IMP DWORD GetModuleFileNameA(HANDLE, char *, DWORD);
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
static HANDLE out; static int failed;
static void print(const char *s) { DWORD n = 0, w; while (s[n]) n++; WriteFile(out, s, n, &w, 0); }
static void check(const char *what, int ok) { print(ok ? "ok    " : "FAIL  "); print(what); print("\n"); if (!ok) failed = 1; }
static int same(const char *a, const char *b, int n) { while (n--) if (*a++ != *b++) return 0; return 1; }
void __cdecl entry(void) {
  out = GetStdHandle((DWORD)-11);
  char tmp[8];
  check("ANT_SERIAL_PORT is unset", GetEnvironmentVariableA("ANT_SERIAL_PORT", tmp, sizeof tmp) == 0);
  HANDLE lib = LoadLibraryA("libusb0.dll");
  check("libusb0.dll loads by name (WINEPATH)", lib != 0);
  if (!lib) ExitProcess(1);
  char where[300] = {0}; GetModuleFileNameA(lib, where, sizeof where); print("      from "); print(where); print("\n");
  void (*init)(void) = GetProcAddress(lib, "usb_init");
  int (*busses)(void) = GetProcAddress(lib, "usb_find_busses");
  int (*devices)(void) = GetProcAddress(lib, "usb_find_devices");
  void *(*open)(void *) = GetProcAddress(lib, "usb_open");
  int (*close)(void *) = GetProcAddress(lib, "usb_close");
  int (*wr)(void *, int, char *, int, int) = GetProcAddress(lib, "usb_interrupt_write");
  int (*rd)(void *, int, char *, int, int) = GetProcAddress(lib, "usb_bulk_read");
  init(); busses();
  check("the bridge finds the stick under /dev/serial/by-id", devices() == 1);
  void *u = open(0);
  check("open", u != 0);
  if (!u) ExitProcess(1);
  HANDLE peer = CreateFileA("Z:\\dev\\antpeer", 0xC0000000, 0, 0, 3, 0, 0);
  check("open the peer", peer != (HANDLE)(long long)-1);
  DWORD n; char buf[16] = {0}, got[16] = {0};
  memcpy(buf, "\xa4\x01\x4a\x00\xef", 5);                 /* ANT reset */
  check("reset written", wr(u, 1, buf, 5, 500) == 5);
  ReadFile(peer, got, 5, &n, 0);
  check("... reaches the stick byte for byte", n == 5 && same(got, buf, 5));
  WriteFile(peer, "\xa4\x01\x6f\x20\xea", 5, &n, 0);     /* startup message */
  memset(got, 0, sizeof got);
  check("startup message read back", rd(u, 0x81, got, sizeof got, 1000) == 5 && same(got, "\xa4\x01\x6f\x20\xea", 5));
  close(u);
  print(failed ? "FAILED\n" : "all passed\n");
  ExitProcess(failed);
}
