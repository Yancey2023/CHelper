-- Run with Perfetto Trace Processor on one Android benchmark trace at a time.
INCLUDE PERFETTO MODULE android.frames.per_frame_metrics;

-- Macrobenchmark traces also include setup. Manual traces use the full capture.
CREATE PERFETTO VIEW chelper_measurement_windows AS
SELECT marker.ts, marker.ts + marker.dur AS end_ts
FROM slice AS marker
JOIN thread_track ON thread_track.id = marker.track_id
JOIN thread USING (utid)
JOIN process USING (upid)
WHERE process.name = 'yancey.chelper.benchmark.test'
  AND marker.name = 'measureBlock' AND marker.dur > 0;

CREATE PERFETTO FUNCTION chelper_in_measurement(frame_ts LONG)
RETURNS BOOL AS
SELECT NOT EXISTS (SELECT 1 FROM chelper_measurement_windows)
  OR EXISTS (SELECT 1 FROM chelper_measurement_windows
    WHERE $frame_ts >= ts AND $frame_ts < end_ts);

CREATE PERFETTO VIEW chelper_frames AS
SELECT frame.*, deadline.overrun, actual.jank_type
FROM android_frames AS frame
LEFT JOIN android_frames_overrun AS deadline USING (frame_id)
LEFT JOIN actual_frame_timeline_slice AS actual ON actual.id = frame.actual_frame_timeline_id
WHERE frame.process_name = 'yancey.chelper.benchmark'
  AND chelper_in_measurement(frame.ts);

-- Report the denominator and missing deadline coverage separately.
SELECT
  count(*) AS app_frames,
  count(overrun) AS frames_with_deadline,
  count(CASE WHEN overrun > 0 THEN 1 END) AS late_frames,
  round(100.0 * count(CASE WHEN overrun > 0 THEN 1 END) / nullif(count(overrun), 0), 2) AS late_pct,
  round(percentile(overrun, 50) / 1e6, 3) AS overrun_p50_ms,
  round(percentile(overrun, 95) / 1e6, 3) AS overrun_p95_ms,
  round(percentile(overrun, 99) / 1e6, 3) AS overrun_p99_ms,
  round(max(overrun) / 1e6, 3) AS max_overrun_ms
FROM chelper_frames;

-- SurfaceFlinger labels describe layers. Several layers can belong to one app frame.
SELECT actual.jank_type, count(*) AS layer_frames
FROM actual_frame_timeline_slice AS actual
JOIN process USING (upid)
WHERE process.name = 'yancey.chelper.benchmark' AND actual.dur > 0
  AND chelper_in_measurement(actual.ts)
GROUP BY actual.jank_type
ORDER BY layer_frames DESC, actual.jank_type;

CREATE PERFETTO VIEW chelper_late_frame_work AS
SELECT frame_id, 'UI' AS role, ui_thread_utid AS utid, do_frame_id AS slice_id
FROM chelper_frames WHERE overrun > 0
UNION ALL
SELECT frame_id, 'RenderThread', render_thread_utid, draw_frame_id
FROM chelper_frames WHERE overrun > 0;

CREATE PERFETTO VIEW chelper_late_frame_scheduling AS
SELECT work.frame_id, work.role, work.slice_id, work_slice.dur AS wall_time,
  sum(CASE WHEN state.state = 'Running' THEN
    min(state.ts + state.dur, work_slice.ts + work_slice.dur) - max(state.ts, work_slice.ts)
  END) AS running_time,
  sum(CASE WHEN state.state IN ('R', 'R+') THEN
    min(state.ts + state.dur, work_slice.ts + work_slice.dur) - max(state.ts, work_slice.ts)
  END) AS runnable_time,
  sum(CASE WHEN state.state GLOB 'D*' THEN
    min(state.ts + state.dur, work_slice.ts + work_slice.dur) - max(state.ts, work_slice.ts)
  END) AS uninterruptible_time,
  count(state.id) AS scheduling_slices
FROM chelper_late_frame_work AS work
JOIN slice AS work_slice ON work_slice.id = work.slice_id AND work_slice.dur > 0
LEFT JOIN thread_state AS state ON state.utid = work.utid AND state.dur > 0
  AND state.ts < work_slice.ts + work_slice.dur AND state.ts + state.dur > work_slice.ts
GROUP BY work.frame_id, work.role, work.slice_id;

-- Separate elapsed time, CPU execution and scheduling waits. A direct child is a
-- candidate for inspection without double-counting nested slices as extra work.
SELECT frame.frame_id, round((frame.ts - trace_start()) / 1e9, 6) AS trace_second,
  round(frame.overrun / 1e6, 3) AS overrun_ms, frame.jank_type, work.role,
  round(work.wall_time / 1e6, 3) AS work_ms,
  CASE WHEN work.scheduling_slices > 0 THEN round(coalesce(work.running_time, 0) / 1e6, 3) END AS running_ms,
  CASE WHEN work.scheduling_slices > 0 THEN round(coalesce(work.runnable_time, 0) / 1e6, 3) END AS runnable_ms,
  CASE WHEN work.scheduling_slices > 0 THEN round(coalesce(work.uninterruptible_time, 0) / 1e6, 3) END AS uninterruptible_ms,
  (SELECT child.name FROM slice AS child WHERE child.parent_id = work.slice_id
    AND child.dur > 0 ORDER BY child.dur DESC, child.id LIMIT 1) AS longest_child
FROM chelper_frames AS frame
LEFT JOIN chelper_late_frame_scheduling AS work USING (frame_id)
WHERE frame.overrun > 0
ORDER BY frame.overrun DESC, frame.frame_id, work.role;
