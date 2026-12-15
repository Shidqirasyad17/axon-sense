const DOT_COLOR = {
  normal: 'bg-emerald-400',
  warning: 'bg-[#DBB000]',
  critical: 'bg-rose-400',
  muted: 'bg-orange-400',
  info: 'bg-sky-300',
};

export function EventLog({ logs, onClear }) {
  return (
    <div className="bg-[#0c4a6e]/80 backdrop-blur-md border border-white/15 rounded-xl p-4 sm:p-5 shadow-md shadow-black/10">
      <div className="flex items-center justify-between mb-4">
        <h2 className="text-sm font-medium text-white">Riwayat Kejadian</h2>
        {logs.length > 0 && (
          <button
            type="button"
            onClick={onClear}
            className="text-xs text-sky-200/75 hover:text-[#DBB000] transition cursor-pointer"
          >
            Bersihkan
          </button>
        )}
      </div>

      {logs.length === 0 ? (
        <p className="text-xs text-sky-200/60 py-6 text-center">
          Belum ada kejadian tercatat.
        </p>
      ) : (
        <ul className="divide-y divide-white/10">
          {logs.map((entry) => (
            <li
              key={entry.id}
              className="py-2.5 flex items-start justify-between gap-4 text-sm"
            >
              <div className="flex items-start gap-2.5 min-w-0">
                <span
                  className={`w-2 h-2 rounded-full mt-1.5 shrink-0 ${
                    DOT_COLOR[entry.level] || DOT_COLOR.info
                  }`}
                />
                <div className="min-w-0">
                  <div className="text-white text-xs sm:text-sm font-medium">
                    {entry.title}
                  </div>
                  {entry.detail && (
                    <div className="text-xs text-sky-200/70 truncate">
                      {entry.detail}
                    </div>
                  )}
                </div>
              </div>
              <span className="text-xs text-sky-200/65 tabular-nums shrink-0">
                {entry.time}
              </span>
            </li>
          ))}
        </ul>
      )}

      <p className="mt-4 pt-3 border-t border-white/10 text-[11px] text-sky-200/55">
        Catatan: Riwayat ini tersimpan sementara selama tab browser terbuka (bukan penyimpanan permanen).
      </p>
    </div>
  );
}
