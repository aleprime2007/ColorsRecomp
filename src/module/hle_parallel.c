// ColorsRecomp: persistent worker pool for compute-heavy HLE stages.

#include "hle_parallel.h"

#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <pthread.h>
#include <unistd.h>
#endif

#define COLORS_HLE_MAX_WORKERS 8

typedef struct
{
  ColorsHleTaskFn fn;
  void* user;
  uint32_t task_count;
  uint32_t next_task;
  uint64_t generation;
} ColorsHleJob;

#if !defined(_WIN32)
static pthread_once_t s_pool_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t s_pool_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_pool_wake = PTHREAD_COND_INITIALIZER;
static pthread_cond_t s_pool_done = PTHREAD_COND_INITIALIZER;
static int s_worker_count;
static int s_workers_pending;
static int s_workers_active;
static bool s_job_active;
static uint64_t s_generation;
static ColorsHleJob s_job;
static int s_pool_ready;

typedef struct
{
  uint32_t worker_index;
} ColorsHleWorkerArg;

static ColorsHleWorkerArg s_worker_args[COLORS_HLE_MAX_WORKERS];

static void* colors_hle_pool_worker_main(void* arg)
{
  const uint32_t worker_index = ((ColorsHleWorkerArg*)arg)->worker_index;
  uint64_t seen_generation = 0;
  for (;;)
  {
    pthread_mutex_lock(&s_pool_mutex);
    while (s_generation == seen_generation)
      pthread_cond_wait(&s_pool_wake, &s_pool_mutex);
    seen_generation = s_generation;
    if (s_workers_pending > 0)
      --s_workers_pending;
    ++s_workers_active;
    const ColorsHleJob job = s_job;
    pthread_mutex_unlock(&s_pool_mutex);

    for (;;)
    {
      const uint32_t task = __atomic_fetch_add(&s_job.next_task, 1u,
                                               __ATOMIC_RELAXED);
      if (task >= job.task_count)
        break;
      job.fn(job.user, task, worker_index);
    }

    pthread_mutex_lock(&s_pool_mutex);
    --s_workers_active;
    if (s_workers_pending == 0 && s_workers_active == 0)
      pthread_cond_broadcast(&s_pool_done);
    pthread_mutex_unlock(&s_pool_mutex);
  }
  return NULL;
}

static void colors_hle_pool_init_once(void)
{
  int n = 0;
  const char* env = getenv("COLORS_HLE_WORKERS");
  if (env && *env)
  {
    char* end = NULL;
    long v = strtol(env, &end, 0);
    if (end != env && v >= 0 && v <= COLORS_HLE_MAX_WORKERS)
      n = (int)v;
    else
      n = -1;
  }
  if (n < 0)
  {
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    if (cpus < 2)
      cpus = 2;
    if (cpus > COLORS_HLE_MAX_WORKERS + 1)
      cpus = COLORS_HLE_MAX_WORKERS + 1;
    n = (int)cpus - 1; // caller participates as an extra worker
    if (n < 1)
      n = 1;
    if (n > 3)
      n = 3; // keep background helpers modest; enough for short HLE bursts
  }
  s_worker_count = n;
  int started = 0;
  for (int i = 0; i < n; ++i)
  {
    s_worker_args[i].worker_index = (uint32_t)(i + 1);
    pthread_t tid;
    if (pthread_create(&tid, NULL, colors_hle_pool_worker_main,
                       &s_worker_args[i]) == 0)
    {
      pthread_detach(tid);
      ++started;
    }
  }
  s_worker_count = started;
  s_pool_ready = started > 0 ? 1 : 0;
}
#endif

bool colors_hle_parallel_available(void)
{
#if !defined(_WIN32)
  pthread_once(&s_pool_once, colors_hle_pool_init_once);
  return s_pool_ready && s_worker_count > 0;
#else
  return false;
#endif
}

void colors_hle_parallel_tasks(uint32_t task_count, uint32_t min_parallel,
                               ColorsHleTaskFn fn, void* user)
{
  if (task_count == 0u || !fn)
    return;
#if !defined(_WIN32)
  pthread_once(&s_pool_once, colors_hle_pool_init_once);
  if (!s_pool_ready || s_worker_count <= 0 || task_count < min_parallel ||
      min_parallel == 0u)
  {
    for (uint32_t i = 0; i < task_count; ++i)
      fn(user, i, 0u);
    return;
  }

  pthread_mutex_lock(&s_pool_mutex);
  s_job.fn = fn;
  s_job.user = user;
  s_job.task_count = task_count;
  __atomic_store_n(&s_job.next_task, 0u, __ATOMIC_RELAXED);
  s_job.generation = s_generation + 1u;
  s_workers_pending = s_worker_count;
  s_job_active = true;
  ++s_generation;
  pthread_cond_broadcast(&s_pool_wake);
  pthread_mutex_unlock(&s_pool_mutex);

  for (;;)
  {
    const uint32_t task = __atomic_fetch_add(&s_job.next_task, 1u,
                                             __ATOMIC_RELAXED);
    if (task >= task_count)
      break;
    fn(user, task, 0u);
  }

  pthread_mutex_lock(&s_pool_mutex);
  while (s_workers_pending > 0 || s_workers_active > 0)
    pthread_cond_wait(&s_pool_done, &s_pool_mutex);
  s_job_active = false;
  pthread_mutex_unlock(&s_pool_mutex);
#else
  (void)min_parallel;
  for (uint32_t i = 0; i < task_count; ++i)
    fn(user, i, 0u);
#endif
}
