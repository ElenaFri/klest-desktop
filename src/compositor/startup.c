/*
 * Klest — launching helper programs from the compositor (ADR 0009).
 *
 * Both the Alt+Return terminal binding and the session autostart list spawn
 * detached shell commands; this module is the single place that does it.
 */

#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include <wlr/util/log.h>

#include "startup.h"
#include "config/config.h"

#ifdef KLEST_COVERAGE
/* gcov only writes counters on a normal exit(): the launcher children below
 * end via _exit()/exec() instead. Hand the profiler its data at the two
 * points every child actually reaches; the _exit() error paths stay
 * untouched because none of them can execute in a healthy session. */
extern void __gcov_dump(void);
#define KLEST_COVERAGE_CHECKPOINT() __gcov_dump()
#else
#define KLEST_COVERAGE_CHECKPOINT() ((void)0)
#endif

void klest_startup_exec(const char *cmd)
{
	if (cmd == NULL || cmd[0] == '\0') {
		return;
	}
	pid_t supervisor = fork();
	if (supervisor == 0) {
		if (setsid() < 0) {
			_exit(127);
		}
		pid_t command = fork();
		if (command < 0) {
			_exit(127);
		}
		if (command > 0) {
			KLEST_COVERAGE_CHECKPOINT();
			_exit(0);
		}
		KLEST_COVERAGE_CHECKPOINT();
		execl("/bin/sh", "/bin/sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
	if (supervisor < 0) {
		wlr_log(WLR_ERROR, "failed to fork for '%s'", cmd);
		return;
	}

	int status;
	while (waitpid(supervisor, &status, 0) < 0) {
		if (errno == EINTR) {
			continue;
		}
		wlr_log(WLR_ERROR, "failed to wait for launcher for '%s'", cmd);
		return;
	}
	if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
		wlr_log(WLR_ERROR, "failed to launch '%s'", cmd);
	}
}

void klest_startup_run(const struct klest_config *config)
{
	if (config == NULL) {
		return;
	}
	for (size_t i = 0; i < config->autostart_count; i++) {
		wlr_log(WLR_INFO, "autostart: %s", config->autostart[i]);
		klest_startup_exec(config->autostart[i]);
	}
}
