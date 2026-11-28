-- Use a Chromium Perfetto trace with blink.user_timing and benchmark enabled.
-- Mark each interaction once with performance.mark('<name>:begin/end').
INCLUDE PERFETTO MODULE chrome.event_latency;
INCLUDE PERFETTO MODULE chrome.chrome_scrolls_v4;

CREATE PERFETTO TABLE chelper_browser_windows AS
SELECT substr(start.name, 1, length(start.name) - 6) AS scenario,
  start.ts, min(finish.ts) AS end_ts, thread.upid
FROM slice AS start
JOIN slice AS finish ON finish.name = substr(start.name, 1, length(start.name) - 6) || ':end'
  AND finish.track_id = start.track_id AND finish.ts >= start.ts
JOIN thread_track ON thread_track.id = start.track_id
JOIN thread USING (utid)
WHERE start.name GLOB '*:begin' AND start.category = 'blink.user_timing'
  AND finish.category = 'blink.user_timing'
GROUP BY start.id;

-- Restrict pipeline reports to the measured page, excluding browser UI and other processes.
CREATE PERFETTO TABLE chelper_browser_reports AS
SELECT window.scenario, window.upid,
  extract_arg(slice.arg_set_id, 'frame_reporter.layer_tree_host_id') AS host,
  extract_arg(slice.arg_set_id, 'frame_reporter.frame_source') AS source,
  extract_arg(slice.arg_set_id, 'frame_reporter.frame_sequence') AS sequence,
  extract_arg(slice.arg_set_id, 'frame_reporter.affects_smoothness') AS affects_smoothness,
  extract_arg(slice.arg_set_id, 'frame_reporter.state') AS state
FROM slice JOIN track ON track.id = slice.track_id
JOIN chelper_browser_windows AS window ON slice.ts >= window.ts AND slice.ts < window.end_ts
  AND extract_arg(track.dimension_arg_set_id, 'upid') = window.upid
WHERE slice.name = 'PipelineReporter' AND slice.dur >= 0;

-- One begin-frame ID may have multiple reports from separate compositor paths.
WITH host_rank AS (
  SELECT upid, host, row_number() OVER (
    PARTITION BY upid ORDER BY count(CASE WHEN state = 'STATE_PRESENTED_ALL' THEN 1 END) DESC, host
  ) AS position
  FROM chelper_browser_reports WHERE host IS NOT NULL GROUP BY upid, host
), frame AS (
  SELECT scenario, source, sequence, max(affects_smoothness) AS affected,
    max(state IN ('STATE_PRESENTED_ALL', 'STATE_PRESENTED_PARTIAL')) AS presented,
    max(state != 'STATE_NO_UPDATE_DESIRED') AS wanted
  FROM chelper_browser_reports JOIN host_rank USING (upid, host)
  WHERE position = 1 AND source IS NOT NULL AND sequence IS NOT NULL
  GROUP BY scenario, upid, source, sequence
)
SELECT scenario, count(frame.sequence) AS begin_frames, coalesce(sum(wanted), 0) AS frames_with_updates,
  coalesce(sum(presented), 0) AS presented, coalesce(sum(affected), 0) AS affected_smoothness
FROM (SELECT DISTINCT scenario FROM chelper_browser_windows)
LEFT JOIN frame USING (scenario)
GROUP BY scenario ORDER BY scenario;

-- Use presentation feedback. Inputs without feedback, including coalesced events, have no latency sample.
SELECT window.scenario, input.event_type, count(*) AS inputs,
  count(input.presentation_timestamp) AS inputs_with_presentation,
  round(percentile((input.presentation_timestamp - input.ts) / 1e6, 50), 3) AS latency_p50_ms,
  round(percentile((input.presentation_timestamp - input.ts) / 1e6, 95), 3) AS latency_p95_ms,
  round(max((input.presentation_timestamp - input.ts) / 1e6), 3) AS max_latency_ms
FROM chrome_event_latencies AS input JOIN track ON track.id = input.track_id
JOIN chelper_browser_windows AS window ON input.ts >= window.ts AND input.ts < window.end_ts
  AND extract_arg(track.dimension_arg_set_id, 'upid') = window.upid
WHERE input.event_type IN ('KEY_PRESSED', 'FIRST_GESTURE_SCROLL_UPDATE', 'GESTURE_SCROLL_UPDATE',
  'INERTIAL_GESTURE_SCROLL_UPDATE')
GROUP BY window.scenario, input.event_type ORDER BY window.scenario, input.event_type;

-- Scroll Jank V4 counts presented scroll frames independently of PipelineReporter.
SELECT window.scenario, count(*) AS scroll_frames_with_v4_coverage,
  count(CASE WHEN result.is_janky THEN 1 END) AS scroll_frames_janky
FROM chrome_scroll_jank_v4_results AS result
JOIN slice ON slice.id = result.id
JOIN track ON track.id = slice.track_id
JOIN chelper_browser_windows AS window ON result.ts >= window.ts AND result.ts < window.end_ts
  AND extract_arg(track.dimension_arg_set_id, 'upid') = window.upid
GROUP BY window.scenario ORDER BY window.scenario;
