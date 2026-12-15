import { useEffect, useState } from 'react';
import { Menu } from 'lucide-react';

const TITLES = {
  overview: 'Ringkasan',
  logs: 'Riwayat',
  settings: 'Pengaturan',
};

function formatTimeAgo(timestamp, now) {
  if (!timestamp) return 'Belum ada data';
  const sec = Math.max(0, Math.floor((now - timestamp) / 1000));
  if (sec < 5) return 'Baru saja';
  if (sec < 60) return `${sec} dtk lalu`;
  const min = Math.floor(sec / 60);
  if (min < 60) return `${min} mnt lalu`;
  return `${Math.floor(min / 60)} jam lalu`;
}

export function Header({ activeTab, lastUpdated, onOpenMobile }) {
  const [now, setNow] = useState(() => Date.now());

  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 1000);
    return () => clearInterval(timer);
  }, []);

  return (
    <header className="sticky top-0 z-20 h-14 bg-black/10 backdrop-blur-md border-b border-white/15 px-4 sm:px-6 flex items-center justify-between">
      <div className="flex items-center gap-3">
        <button
          type="button"
          onClick={onOpenMobile}
          className="lg:hidden p-1.5 -ml-1.5 text-sky-100 hover:bg-white/10 rounded-lg cursor-pointer"
          aria-label="Buka menu"
        >
          <Menu className="w-5 h-5" />
        </button>
        <h1 className="text-sm font-semibold text-white">
          {TITLES[activeTab] || 'Ringkasan'}
        </h1>
      </div>

      <span className="text-xs text-sky-100/75 tabular-nums">
        {formatTimeAgo(lastUpdated, now)}
      </span>
    </header>
  );
}
