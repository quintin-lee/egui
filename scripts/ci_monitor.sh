#!/usr/bin/env bash
# ci_monitor.sh — Monitor GitHub Actions CI status.
#
# Usage:
#   scripts/ci_monitor.sh [options] [branch]
#
# Options:
#   -w, --watch       Poll until the current run completes, then exit.
#   -d, --daemon      Run as a long-lived monitor: track every new run on the
#                     branch, print a summary when each completes, and keep
#                     waiting for the next one.  Stops on Ctrl-C.
#   -p, --poll N      Set the poll interval in seconds (default: 30).
#   -h, --help        Show this help.
#
# Exit codes:
#   0  success (or normal Ctrl-C stop in daemon mode)
#   1  run failed
#   2  run cancelled
#   3  unknown / no runs found

set -euo pipefail

POLL_INTERVAL=30
WATCH=false
DAEMON=false

usage() {
  sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'
}

branch=""
while [[ $# -gt 0 ]]; do
  case "$1" in
    -w|--watch)   WATCH=true;  shift ;;
    -d|--daemon)  DAEMON=true; shift ;;
    -p|--poll)    shift; POLL_INTERVAL="${1:?-p needs a value}"; shift ;;
    -h|--help)    usage; exit 0 ;;
    -*)
      echo "Unknown option: $1" >&2; usage; exit 1 ;;
    *)
      branch="$1"; shift ;;
  esac
done

# Resolve branch: argument > current git branch > repo default branch
if [[ -z "$branch" ]]; then
  branch=$(git rev-parse --abbrev-ref HEAD 2>/dev/null || true)
fi
if [[ -z "$branch" || "$branch" == "HEAD" ]]; then
  branch=$(gh repo view --json defaultBranchRef -q .defaultBranchRef.name)
fi

repo="$(gh repo view --json nameWithOwner -q .nameWithOwner)"

# --- helpers ----------------------------------------------------------------

status_emoji() {
  local s="$1"
  case "$s" in
    success)   printf '\033[32m✓\033[0m' ;;
    failure)   printf '\033[31m✗\033[0m' ;;
    cancelled) printf '\033[35m⊘\033[0m' ;;
    *)         printf '\033[33m…\033[0m' ;;
  esac
}

timestamp() {
  date '+%Y-%m-%d %H:%M:%S'
}

# Print a summary block for a single completed run.
# Args: <run-id>
show_run() {
  local run_id="$1"
  local url
  url=$(gh run view "$run_id" --repo "$repo" --json url -q .url 2>/dev/null || echo "")

  echo "──────────────────────────────────────────────────"
  echo " [$(timestamp)]  ${url:-run#$run_id}"
  echo "──────────────────────────────────────────────────"

  # Each line: "job_name\tstatus\tconclusion"
  local jobs
  jobs=$(gh run view "$run_id" --repo "$repo" --json jobs 2>/dev/null \
    | jq -r '.jobs[] | "\(.name)\t\(.status)\t\(.conclusion // "-")"' 2>/dev/null || true)

  local c
  while IFS=$'\t' read -r name status conclusion; do
    [[ -z "$name" ]] && continue
    if [[ "$status" == "completed" ]]; then
      c="$conclusion"
    else
      c="$status"
    fi
    printf '  %s  %-28s  %s\n' "$(status_emoji "$c")" "$name" "$c"
  done <<< "$jobs"
  echo "──────────────────────────────────────────────────"
}

# Latest run id for the branch (empty string if none).
latest_run_id() {
  gh run list --repo "$repo" --branch "$branch" --limit 1 \
    --json databaseId 2>/dev/null \
    | jq -r '.[0].databaseId // empty'
}

run_conclusion() {
  gh run view "$1" --repo "$repo" --json conclusion -q .conclusion
}

run_status() {
  gh run view "$1" --repo "$repo" --json status -q .status
}

# Wait until a specific run reaches 'completed', printing its summary when done.
# Returns the same exit code as the run's conclusion.
wait_for_run() {
  local run_id="$1"
  local status conclusion
  while :; do
    status=$(run_status "$run_id")
    [[ "$status" == "completed" ]] && break
    sleep "$POLL_INTERVAL"
  done
  show_run "$run_id"
  conclusion=$(run_conclusion "$run_id")
  echo "Final status: $conclusion"
  case "$conclusion" in
    success)   return 0 ;;
    failure)   return 1 ;;
    cancelled) return 2 ;;
    *)         return 3 ;;
  esac
}

# --- main -------------------------------------------------------------------

echo "Monitoring CI for repo=$repo branch=$branch"
echo "Poll interval: ${POLL_INTERVAL}s"

# --- single-run / watch mode ------------------------------------------------

if [[ "$DAEMON" != true ]]; then
  run_id=$(latest_run_id)
  if [[ -z "$run_id" ]]; then
    echo "No CI runs found for branch '$branch'."
    exit 3
  fi

  show_run "$run_id"

  status=$(run_status "$run_id")
  if [[ "$status" == "completed" ]]; then
    conclusion=$(run_conclusion "$run_id")
    echo "Final status: $conclusion"
    case "$conclusion" in
      success)   exit 0 ;;
      failure)   exit 1 ;;
      cancelled) exit 2 ;;
      *)         exit 3 ;;
    esac
  fi

  if [[ "$WATCH" != true ]]; then
    echo "Run #$run_id is currently '$status' — use --watch to poll until it finishes."
    exit 0
  fi

  # Watch mode: wait for this run to finish, then exit.
  wait_for_run "$run_id"
  exit $?
fi

# --- daemon mode ------------------------------------------------------------

trap 'echo ""; echo "Stopped at $(timestamp). Bye."; exit 0' INT TERM

last_seen=""   # the run id we last reported a completion for
running_id=""  # the run id currently in-flight

echo "Daemon mode: tracking every new run on '$branch'.  Ctrl-C to stop."
echo ""

while :; do
  # Discover the latest run (tolerate transient GitHub API errors).
  latest=$(latest_run_id 2>/dev/null || true)

  # No runs at all, or no *new* run since the last report → idle wait.
  if [[ -z "$latest" || "$latest" == "$last_seen" ]]; then
    sleep "$POLL_INTERVAL"
    continue
  fi

  # Log only when a new or superseding run is first detected.
  if [[ "$latest" != "$running_id" ]]; then
    if [[ -n "$running_id" ]]; then
      echo "[$(timestamp)]  New run #$latest superseded run #$running_id — switching."
    else
      echo "[$(timestamp)]  Detected new run #$latest — waiting for completion …"
    fi
    running_id="$latest"
  fi

  status=$(run_status "$running_id" 2>/dev/null || true)
  if [[ -z "$status" ]]; then
    sleep "$POLL_INTERVAL"
    continue
  fi

  if [[ "$status" == "completed" ]]; then
    show_run "$running_id"
    conclusion=$(run_conclusion "$running_id")
    echo "[$(timestamp)]  Run #$running_id finished: $conclusion"
    last_seen="$running_id"
    running_id=""
  else
    sleep "$POLL_INTERVAL"
  fi
done
