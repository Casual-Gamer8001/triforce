// Background work of the back end (vk_jobs.cpp): shader translation and pipeline builds run on a few worker threads
// at below-normal priority while the replay goes on, after totk-pc-recomp's vk_pipeline.c background builds. A draw
// whose program or pipeline is not ready yet is left out of its frame, or waits for it (vk_draw.cpp decides).
#pragma once

#include <atomic>
#include <functional>

namespace mkwvk {

/// Queues fn for a worker (urgent: ahead of the others, for work a draw waits on)
/// flag: what the job sets when it is done. A jobs_wait on it while the job is still queued runs the job there and then
/// on_failure: publishes the resource's failed/completed state if fn throws; must not throw.
/// A completion flag alone does not imply success: its resource must describe the failure too.
void jobs_push(std::function<void()> fn, bool urgent = false, const std::atomic<bool>* flag = nullptr,
               std::function<void()> on_failure = {});
/// (Triforce) Queues fn behind every job of jobs_push: a worker takes it only when none of those is queued (work no draw of the
/// game's waits for: the Ray tracing rows' lit variants, vk_rt_lit.cpp). jobs_wait and jobs_wait_for find it as they find the others
void jobs_push_late(std::function<void()> fn, const std::atomic<bool>* flag = nullptr, std::function<void()> on_failure = {});
/// Queues fn for the one thread that runs such jobs one at a time, in order
void jobs_push_serial(std::function<void()> fn, std::function<void()> on_failure = {});
/// Waits until flag is set by a job (which calls jobs_notify after setting it)
void jobs_wait(const std::atomic<bool>& flag);
/// (Triforce) Waits at most ms for flag (vk_draw.cpp, pipe_wait.h: a wait from a frame's budget). Its job, still queued, goes
/// to the front for the next worker, and is not run on the waiting thread: a compile could outlast any bound. True: it is set
bool jobs_wait_for(const std::atomic<bool>& flag, int ms);
void jobs_notify();
int jobs_pending();

} // namespace mkwvk
