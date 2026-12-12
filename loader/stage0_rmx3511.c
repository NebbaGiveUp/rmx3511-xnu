/* Stage 0 for RMX3511: mount /dev/ufs_my_preload (system.apfs) and switch root. */
#include "mini.h"

int
main(int argc, char **argv, char **envp)
{
    char *init_argv[] = { "/hakios/sbin/init", NULL };
    static const char switch_to[] = "/flash hakios";
    int fd = open("/dev/console", O_RDWR, 0), tries;

    (void)argc, (void)argv;
    dup2(fd, 0);
    dup2(fd, 1);
    dup2(fd, 2);
    if (fd > 2) {
        close(fd);
    }
    printf("\n=== stage0-rmx3511: mounting /dev/ufs_my_preload on /flash ===\n");
    for (tries = 0; tries < 50; tries++) {
        if (mount("apfs", "/flash", MNT_RDONLY, (void *)"/dev/ufs_my_preload") == 0) {
            break;
        }
        usleep(100000);
    }
    if (tries == 50) {
        printf("stage0-rmx3511: cannot mount /dev/ufs_my_preload on /flash: %s\n", strerror(errno));
    } else if (sysctlbyname("kern.hakios_switch_root", NULL, NULL, switch_to, sizeof(switch_to) - 1) != 0) {
        printf("stage0-rmx3511: switching root failed: %s\n", strerror(errno));
    } else {
        chdir("/");
        printf("stage0-rmx3511: root switched to /dev/ufs_my_preload, md0 on /hakios\n");
        {
            int xpc_fd = open("/hakios/xpc/launchd.plist", O_RDONLY, 0);
            if (xpc_fd >= 0) {
                close(xpc_fd);
                if (mount("bindfs", "/System/Library/xpc", MNT_RDONLY, (void *)"/hakios/xpc") != 0) {
                    printf("stage0-rmx3511: bindfs /hakios/xpc -> /System/Library/xpc failed: %s\n", strerror(errno));
                } else {
                    printf("stage0-rmx3511: bound /hakios/xpc onto /System/Library/xpc\n");
                }
            }
        }
        execve(init_argv[0], init_argv, envp);
        printf("stage0-rmx3511: cannot run %s: %s\n", init_argv[0], strerror(errno));
    }
    reboot(0x08 /* RB_HALT */);
    return 1;
}
