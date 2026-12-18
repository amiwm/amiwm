#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include <mntent.h>
#include <time.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>
#include "libami.h"
#include "drawinfo.h"

extern void (*md_periodic_func)(void);

char *progname;

Display *dpy;
XContext launchercontext;
struct DrawInfo dri;
Atom appiconmsg;
char *icondir;

struct launcher {
  struct ColorStore colorstore1, colorstore2;
  char cmdline[1];
};

void spawn(const char *cmd)
{
#ifdef HAVE_ALLOCA
  char *line=alloca(strlen(cmd)+4);
#else
  char *line=malloc(strlen(cmd)+4);
  if(line) {
#endif
  sprintf(line, "%s &", cmd);
#ifdef __ultrix
  {
    int pid, status;
    if ((pid = fork ()) == 0) {
      (void) setsid();
      execl ("/bin/sh", "sh", "-c", line, 0);
    } else
      waitpid (pid, &status, 0);
  }
#else
  system(line);
#endif
#ifndef HAVE_ALLOCA
    free(line);
  }
#endif
}

static void broker_cb(XEvent *evt, unsigned long mask)
{
  XPointer ret;

  if(evt->type != ClientMessage || evt->xclient.message_type != appiconmsg)
    return;

  if(!XFindContext(dpy, evt->xclient.window, launchercontext, &ret)) {
    struct launcher *l = (struct launcher*)ret;
    spawn(l->cmdline);
  }
}

static void create_broker()
{
  cx_broker(0, broker_cb);
}

static void create_launcher(char *label, char *icon, char *cmdline)
{
  struct DiskObject *icon_do = NULL;
  Pixmap icon_icon1, icon_icon2;
  Window win;

  struct launcher *l = malloc(sizeof(struct launcher)+strlen(cmdline));
  if (l == NULL) {
    fprintf(stderr, "%s: out of memory!\n", progname);
    exit(1);
  }

  memset(l, 0, sizeof(*l));
  strcpy(l->cmdline, cmdline);

  if (icon != NULL && *icon != 0) {
    int rl=strlen(icon)+strlen(icondir)+2;
#ifdef HAVE_ALLOCA
    char *fn=alloca(rl);
#else
    char fn[1024];
#endif
    sprintf(fn, "%s/%s", icondir, icon);
    fn[strlen(fn)-5]=0;
    icon_do = GetDiskObject(fn);
  }

  if(icon_do == NULL)
    icon_do = GetDefDiskObject(3/*WBTOOL*/);

  if(icon_do == NULL) {
    md_errormsg(md_root, "Failed to load icon");
    md_exit(0);
  }

  icon_icon1 =
    md_image_to_pixmap(md_root, dri.dri_Pens[BACKGROUNDPEN],
		       (struct Image *)icon_do->do_Gadget.GadgetRender,
		       icon_do->do_Gadget.Width, icon_do->do_Gadget.Height,
		       &l->colorstore1);

  icon_icon2 =
    md_image_to_pixmap(md_root, dri.dri_Pens[BACKGROUNDPEN],
		       (struct Image *)icon_do->do_Gadget.SelectRender,
		       icon_do->do_Gadget.Width, icon_do->do_Gadget.Height,
		       &l->colorstore2);

  FreeDiskObject(icon_do);
  XSync(dpy, False);
  win = md_create_appicon(md_root, 0x80000000, 0x80000000,
			  label, icon_icon1, icon_icon2, None);
  XSaveContext(dpy, win, launchercontext, (XPointer)l);
}

static void setup()
{
  XWindowAttributes attr;
  launchercontext = XUniqueContext();
  XGetWindowAttributes(dpy, md_root, &attr);
  init_dri(&dri, dpy, md_root, attr.colormap, False);
  appiconmsg = XInternAtom(dpy, "AMIWM_APPICONMSG", False);
  icondir = get_current_icondir();
  if(!icondir) icondir="";
}

#define maxIcons 64
static struct fs *entries;

struct fs {
//  char path[256];
  Window win;
  struct launcher *ln;
};

void rescan() {
  // do not hog the CPU with scans
  static struct timespec last;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  if (now.tv_sec - last.tv_sec < 5)
    return;
  last = now;
  
  // todo scan for new entries. we will
  // rebuild entries list since we don't
  // have a linked list setup

  // todo probe each existing mount
  // to see if it's removed

  // apply new entries, spawn
  // or kill launchers
}

int main(int argc, char *argv[])
{
  char *arg=md_init(argc, argv);
  progname=argv[0];

  if(!(dpy = md_display())) {
    fprintf(stderr, "%s: cannot connect to X server %s\n", progname,
	    XDisplayName(NULL));
    exit(1);
  }
  if(arg) {
    setup();
    create_broker();
    #define ntypes 4
    char *icons[ntypes];
    enum {
      FS_TYPE_RAM,
      FS_TYPE_INTERNAL,
      FS_TYPE_REMOVABLE,
      FS_TYPE_OPTICAL
//      FS_TYPE_TAPE
    };

    entries = malloc(maxIcons * sizeof(struct fs));

    unsigned long n = 0;
    for (char *p = strtok(arg, ":"); p != NULL && n < ntypes; p = strtok(NULL, ":"))
      icons[n++] = p;

    /// XXX BSD support?
    FILE *ml = setmntent("/proc/mounts", "r");
    struct mntent *e;
    if (!ml) {
      fprintf(stderr, "%s: can't get mounts list", progname);
      exit(1);
    }
    while (e = getmntent(ml)) {
      #define nblocked 6
      static char *blacklist[nblocked] = {
          "/dev",
          "/proc",
          "/sys",
          "/boot",
          "/run",
          "/var/lib/docker" // XXX how do snap and flatpak fall into this?
      };
      char *fstype;
      unsigned short type = FS_TYPE_INTERNAL;
      unsigned short isBlocked = 0;

      if (
        !strcmp(e->mnt_type, "tmpfs")
      ||!strcmp(e->mnt_type, "ramfs")
      ) {
        type = FS_TYPE_RAM;
        goto assign;
      }

      if (
        !strcmp(e->mnt_type, "iso9660")
      ||!strcmp(e->mnt_type, "udf")
      ) {
        type = FS_TYPE_OPTICAL;
        goto assign;
      }

      // todo detect removable

      assign:
      fstype = icons[type];
      for (unsigned i = 0; i < nblocked; i++) {
        char *b = blacklist[i];
        // user-space mounters often use /run
        if (strncmp(e->mnt_dir, b, strlen(b)) == 0
        && fstype != icons[FS_TYPE_OPTICAL]              // removable media probably isn't
        && fstype != icons[FS_TYPE_REMOVABLE]            // a program-generated tmpfs :)
        && strncmp(e->mnt_dir, "/run/media", 11) != 0) { // <-- specifically allow udisks
          isBlocked = 1; break;
        } //goto path_blocked;
      }
      
      // the tokenizer won't generate empty strings
      if (!isBlocked && *fstype != ' ') {
        char cmd[strlen("xdg-open ") + strlen(e->mnt_dir)];
        strcpy(cmd, "xdg-open ");
        strcat(cmd, e->mnt_dir);
        create_launcher(e->mnt_dir, fstype, cmd);
      } // path_blocked:
    }
    endmntent(ml);
    md_periodic_func = rescan;
    md_main_loop();
  }
  free(entries);
  return 0;
}
#undef linelen
#undef nblocked
#undef ntypes // avoid name conflict
