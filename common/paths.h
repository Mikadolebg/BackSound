#ifndef BACKSOUND_PATHS_H
#define BACKSOUND_PATHS_H

/* Title ID of the app the user launches. Its package also holds the
   background service, as eboot2.bin: the app's companion, which the
   system's audio server (NPXS21007) launches under the title ShellCore
   gives the app at install (NPXS20981 to NPXS20990), the app's param.sfo
   having the category "gdn" (daemon/core.h, app/service.c). */
#define BS_APP_ID "BKSN00001"

/* Data shared by both processes, outside the app sandbox (both leave it
   at startup). */
#define BS_HOME        "/user/home/backsound"
#define BS_SOCKET      BS_HOME "/service.sock"
#define BS_LOG         BS_HOME "/backsound.log"
#define BS_UI_CONF     BS_HOME "/ui.conf"
#define BS_SERVICE_CONF BS_HOME "/service.conf"
/* The service's process id, and the digest of the eboot2.bin it runs
   from: the app replaces a service an older package started. */
#define BS_SERVICE_PID BS_HOME "/service.pid"
/* The remote control page's TLS key and certificate (daemon/tls.h). */
#define BS_TLS_DIR     BS_HOME "/tls"

/* The library: a folder named BackSound, in any case, in /data and at the
   root of each USB drive. The app creates /data/BackSound when /data has
   none. */
#define BS_LIBRARY_NAME   "BackSound"
#define BS_LIBRARY_PARENT "/data"
#define BS_USB_PARENT     "/mnt/usb%d"
#define BS_USB_COUNT      8

/* The service in the app's package: seen from the app outside its
   sandbox, and from the service itself before it leaves its own. */
#define BS_SERVICE_EBOOT_APP  "/mnt/sandbox/" BS_APP_ID "_000/app0/eboot2.bin"
#define BS_SERVICE_EBOOT_SELF "/app0/eboot2.bin"

#endif
