const STATE_CONFIG = {
  CALIBRATING: {
    dot: 'bg-sky-300 animate-pulse',
    wrap: 'bg-[#0c4a6e]/80 border-white/15 text-sky-100',
    text: 'Kalibrasi sensor udara...',
  },
  NORMAL: {
    dot: 'bg-emerald-400',
    wrap: 'bg-[#0c4a6e]/80 border-white/15 text-white',
    text: 'Aman — Kondisi ruangan normal',
  },
  WARNING: {
    dot: 'bg-[#DBB000]',
    wrap: 'bg-[#DBB000]/20 border-[#DBB000]/50 text-amber-100',
    text: 'Waspada — Suhu meningkat atau kualitas udara menurun',
  },
  CRITICAL: {
    dot: 'bg-rose-400',
    wrap: 'bg-rose-600/35 border-rose-400/60 text-white',
    text: 'Bahaya — Melewati batas aman, alarm berbunyi',
  },
  MUTED: {
    dot: 'bg-orange-400',
    wrap: 'bg-orange-500/25 border-orange-300/50 text-orange-100',
    text: 'Alarm dimatikan — Kondisi ruangan masih belum aman',
  },
};

export function StatusBanner({
  state,
  calRemaining,
  deviceOnline,
  hasData,
  pendingCmd,
  ackFeedback,
  onMute,
}) {
  const isWaiting = !deviceOnline && !hasData;
  const current = isWaiting
    ? {
        dot: 'bg-white/40',
        wrap: 'bg-[#0c4a6e]/70 border-white/15 text-sky-100/80',
        text: 'Menunggu data dari alat...',
      }
    : STATE_CONFIG[state] || STATE_CONFIG.NORMAL;

  const displayText =
    !isWaiting && state === 'CALIBRATING' && calRemaining > 0
      ? `Kalibrasi sensor udara (${calRemaining} dtk tersisa)`
      : current.text;

  const isMuting = pendingCmd === 'MUTE';

  return (
    <div className="space-y-2">
      <div
        className={`flex flex-wrap items-center justify-between gap-3 px-4 py-3 rounded-xl border backdrop-blur-md text-sm ${current.wrap}`}
      >
        <div className="flex items-center gap-2.5">
          <span className={`w-2 h-2 rounded-full shrink-0 ${current.dot}`} />
          <span className="font-medium">{displayText}</span>
        </div>

        {!isWaiting && state === 'CRITICAL' && (
          <button
            type="button"
            onClick={onMute}
            disabled={isMuting}
            className="px-3 py-1.5 rounded-lg bg-[#DBB000] hover:bg-[#c9a200] disabled:opacity-60 text-slate-950 text-xs font-semibold transition cursor-pointer disabled:cursor-wait"
          >
            {isMuting ? 'Mengirim...' : 'Matikan Alarm'}
          </button>
        )}
      </div>

      {ackFeedback && ackFeedback.cmd === 'MUTE' && (
        <div
          className={`px-3.5 py-2 rounded-lg text-xs border ${
            ackFeedback.ok
              ? 'bg-emerald-500/20 border-emerald-400/40 text-emerald-100'
              : 'bg-rose-500/25 border-rose-400/50 text-rose-100'
          }`}
        >
          {ackFeedback.text}
        </div>
      )}
    </div>
  );
}
