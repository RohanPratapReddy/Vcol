// Only for the buttons of a notification: tells the page of Vcol which job is meant, and brings it to the front. It answers no requests and keeps nothing.
addEventListener('notificationclick', (e) => {
  e.notification.close();
  if (e.action === 'close') return;
  e.waitUntil(
    clients.matchAll({ type: 'window', includeUncontrolled: true }).then((pages) => {
      const job = e.notification.data?.job;
      for (const p of pages) p.postMessage({ job });
      return pages[0]?.focus();
    }),
  );
});
