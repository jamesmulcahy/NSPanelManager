const CHECK_INTERVAL_MS = 1000;
// Timers run at most this late while the page is visible. A larger gap means that the computer was asleep.
const SLEEP_GAP_MS = 15000;

// Calls onPause when the page is hidden (another tab, minimized, screen locked) and onResume when it is visible again.
// A computer may go to sleep without the page being hidden first, so waking up also calls onResume.
// static/stomp_wrapper.js does the same for the pages' non-React connection.
export const watchPageActivity = (onPause: () => void, onResume: () => void) => {
  let lastCheck = Date.now();

  const handleVisibilityChange = () => {
    lastCheck = Date.now();
    if (document.hidden) {
      onPause();
    } else {
      onResume();
    }
  };

  const interval = setInterval(() => {
    const wasAsleep = Date.now() - lastCheck > SLEEP_GAP_MS;
    lastCheck = Date.now();
    if (wasAsleep && !document.hidden) {
      onResume();
    }
  }, CHECK_INTERVAL_MS);

  document.addEventListener("visibilitychange", handleVisibilityChange);
  return () => {
    clearInterval(interval);
    document.removeEventListener("visibilitychange", handleVisibilityChange);
  };
};
