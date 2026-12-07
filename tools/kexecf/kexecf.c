// kexecf - minimal kexec for the iPhone 6s RAM payloads (busybox has no kexec), file loader only.
//   kexecf load IMAGE [INITRD] [CMDLINE]   kexec_file_load: the kernel reuses the running device tree (m1n1's
//                                         fixups included) and adds linux,booted-from-kexec
//   kexecf unload
//   kexecf exec                           sync, then reboot(LINUX_REBOOT_CMD_KEXEC): devices shut down, jump
// IMAGE must be an arm64 Image (not the EFI zboot vmlinuz). On the A9 with spin-table secondaries the running
// kernel must have been booted with nr_cpus=1 (arm64 refuses kexec while spin-table CPUs are possible).
// Build: tools/kexecf/build.sh (static aarch64 musl).
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/syscall.h>
#include <sys/reboot.h>
#include <linux/kexec.h>
#include <linux/reboot.h>

int main(int argc, char **argv)
{
	if (argc >= 3 && !strcmp(argv[1], "load")) {
		int kfd = open(argv[2], O_RDONLY), ifd = -1;
		unsigned long flags = 0;
		const char *cmd = argc >= 5 ? argv[4] : "";
		if (kfd < 0) {
			perror(argv[2]);
			return 1;
		}
		if (argc >= 4 && argv[3][0] && strcmp(argv[3], "-")) {
			if ((ifd = open(argv[3], O_RDONLY)) < 0) {
				perror(argv[3]);
				return 1;
			}
		} else
			flags |= KEXEC_FILE_NO_INITRAMFS;
		if (syscall(SYS_kexec_file_load, kfd, ifd, strlen(cmd) + 1, cmd, flags) < 0) {
			fprintf(stderr, "kexec_file_load: %s%s\n", strerror(errno),
				errno == EBUSY ? " (CPUs stuck: boot with nr_cpus=1)" : "");
			return 1;
		}
		printf("kexecf: loaded %s%s%s, cmdline \"%s\"\n", argv[2], ifd >= 0 ? " + " : "",
		       ifd >= 0 ? argv[3] : "", cmd);
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "unload")) {
		if (syscall(SYS_kexec_file_load, -1, -1, 0, NULL, KEXEC_FILE_UNLOAD) < 0) {
			perror("kexec unload");
			return 1;
		}
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "exec")) {
		sync();
		if (reboot(LINUX_REBOOT_CMD_KEXEC) < 0) {
			perror("reboot(KEXEC)");
			return 1;
		}
		return 0;
	}
	fprintf(stderr, "usage: kexecf load IMAGE [INITRD|-] [CMDLINE] | unload | exec\n");
	return 2;
}
