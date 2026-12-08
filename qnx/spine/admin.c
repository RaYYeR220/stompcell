/* The spine's admin thread (low priority): starts cell processes, restarts
 * them after they die, carries out kill requests from the control process,
 * and reaps children. It never touches audio. */
#include "admin.h"

#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "rt.h"

extern char **environ;

static sc_admin_cfg g_cfg;
static pthread_t g_thread;
static volatile int g_stop;

static int spawn_cell(int k) {
  char cpu[16], budget[24];
  snprintf(cpu, sizeof(cpu), "%d", g_cfg.cpu);
  snprintf(budget, sizeof(budget), "%llu", (unsigned long long)(g_cfg.budget_ns[k] / 1000));
  char *argv[] = {(char *)g_cfg.cell_path, (char *)sc_stage_name(k), "--assets", (char *)g_cfg.assets_dir,
                  "--cpu", cpu, "--budget-us", budget, NULL};
  pid_t pid;
  int rc = posix_spawn(&pid, g_cfg.cell_path, NULL, NULL, argv, environ);
  if (rc != 0) {
    fprintf(stderr, "spine: cannot start %s cell: %s\n", sc_stage_name(k), strerror(rc));
    return -1;
  }
  atomic_fetch_add_explicit(&g_cfg.shm->cell[k].starts, 1u, memory_order_relaxed);
  return 0;
}

static void *admin_main(void *arg) {
  (void)arg;
  struct sched_param sp = {.sched_priority = SC_PRIO_ADMIN};
  pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);
  uint64_t next_spawn[SC_N_STAGES] = {0};
  uint64_t starting_since[SC_N_STAGES] = {0};
  uint64_t kills_seen[SC_N_STAGES] = {0};
  while (!g_stop) {
    const uint64_t now = sc_now_ns();
    for (int k = 0; k < SC_N_STAGES; k++) {
      sc_shm_cell *c = &g_cfg.shm->cell[k];
      const sc_cell_link link = atomic_load_explicit(&c->link, memory_order_acquire);
      /* kill requests from the control process (the demo's "kill the amp") */
      const uint64_t kr = atomic_load_explicit(&c->kill_req, memory_order_acquire);
      if (kr != kills_seen[k]) {
        kills_seen[k] = kr;
        const int pid = atomic_load_explicit(&c->pid, memory_order_relaxed);
        if (pid > 0) kill(pid, SIGKILL);
      }
      if ((link == SC_LINK_ABSENT || link == SC_LINK_GONE) && now >= next_spawn[k]) {
        atomic_store_explicit(&c->fault, SC_CF_NONE, memory_order_relaxed); /* a fresh process */
        if (spawn_cell(k) == 0) {
          atomic_store_explicit(&c->link, SC_LINK_STARTING, memory_order_release);
          starting_since[k] = now;
        }
        next_spawn[k] = now + g_cfg.restart_delay_ns;
      } else if (link == SC_LINK_STARTING && now - starting_since[k] > 5000000000ull) {
        atomic_store_explicit(&c->link, SC_LINK_GONE, memory_order_release); /* never said hello */
      }
    }
    while (waitpid(-1, NULL, WNOHANG) > 0) {
    }
    struct timespec ts = {0, 2000000}; /* 2 ms */
    nanosleep(&ts, NULL);
  }
  return NULL;
}

int sc_admin_start(const sc_admin_cfg *cfg) {
  g_cfg = *cfg;
  g_stop = 0;
  return pthread_create(&g_thread, NULL, admin_main, NULL);
}

void sc_admin_stop(void) {
  g_stop = 1;
  pthread_join(g_thread, NULL);
}
