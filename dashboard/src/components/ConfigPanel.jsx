import { useState } from 'react';

export function ConfigPanel({
  config,
  brokerConnected,
  isCalibrating,
  pendingCmd,
  ackFeedback,
  onUpdateConfig,
  onCalibrate,
}) {
  const [draftTemp, setDraftTemp] = useState(null);
  const [draftAirPct, setDraftAirPct] = useState(null);

  const tempMax = draftTemp ?? config.temp_max;
  const airMaxPct = draftAirPct ?? config.air_max_pct;

  const parsedTemp = parseFloat(tempMax);
  const parsedAirPct = parseInt(airMaxPct, 10);
  const isChanged =
    !Number.isNaN(parsedTemp) &&
    !Number.isNaN(parsedAirPct) &&
    (parsedTemp !== Number(config.temp_max) ||
      parsedAirPct !== Number(config.air_max_pct));

  const handleSubmit = async (e) => {
    e.preventDefault();
    if (Number.isNaN(parsedTemp) || Number.isNaN(parsedAirPct)) return;

    const ok = await onUpdateConfig({
      temp_max: parsedTemp,
      air_max_pct: parsedAirPct,
    });

    if (ok) {
      setDraftTemp(null);
      setDraftAirPct(null);
    }
  };

  return (
    <div className="space-y-4 max-w-md">
      <div className="bg-[#0c4a6e]/80 backdrop-blur-md border border-white/15 rounded-xl p-5 shadow-md shadow-black/10">
        <h2 className="text-sm font-medium text-white">Batas Bahaya</h2>
        <p className="text-xs text-sky-200/75 mt-1 mb-5">
          Alarm berbunyi jika suhu atau penurunan kualitas udara melewati batas ini.
        </p>

        <form onSubmit={handleSubmit} className="space-y-4">
          <div>
            <label
              htmlFor="temp-max-input"
              className="block text-xs font-medium text-sky-100 mb-1.5"
            >
              Batas Suhu (°C)
            </label>
            <input
              id="temp-max-input"
              type="number"
              step="0.5"
              min="10"
              max="60"
              value={tempMax}
              onChange={(e) => setDraftTemp(e.target.value)}
              className="w-full bg-[#082f49]/70 border border-white/20 rounded-lg px-3 py-2 text-sm text-white tabular-nums focus:outline-none focus:border-[#DBB000]"
              required
            />
          </div>

          <div>
            <label
              htmlFor="air-max-input"
              className="block text-xs font-medium text-sky-100 mb-1.5"
            >
              Batas Kualitas Udara (% di atas normal)
            </label>
            <input
              id="air-max-input"
              type="number"
              step="5"
              min="10"
              max="95"
              value={airMaxPct}
              onChange={(e) => setDraftAirPct(e.target.value)}
              className="w-full bg-[#082f49]/70 border border-white/20 rounded-lg px-3 py-2 text-sm text-white tabular-nums focus:outline-none focus:border-[#DBB000]"
              required
            />
            <p className="text-xs text-sky-200/65 mt-1.5">
              Waspada aktif di{' '}
              <span className="text-[#DBB000] font-medium tabular-nums">
                +{Number.isNaN(parsedAirPct) ? '—' : Math.round(parsedAirPct * 0.8)} %
              </span>
              .
            </p>
          </div>

          <div className="flex items-center gap-3 pt-1">
            <button
              type="submit"
              disabled={!brokerConnected || !isChanged || pendingCmd === 'CONFIG'}
              className="px-4 py-2 rounded-lg bg-[#DBB000] hover:bg-[#c9a200] disabled:bg-white/10 disabled:text-sky-200/40 text-slate-950 text-xs font-semibold transition cursor-pointer disabled:cursor-not-allowed"
            >
              {pendingCmd === 'CONFIG' ? 'Mengirim...' : 'Simpan'}
            </button>

            {ackFeedback && (
              <span
                className={`text-xs ${
                  ackFeedback.ok ? 'text-emerald-300' : 'text-rose-300'
                }`}
              >
                {ackFeedback.text}
              </span>
            )}
          </div>
        </form>
      </div>

      <div className="bg-[#0c4a6e]/80 backdrop-blur-md border border-white/15 rounded-xl p-5 shadow-md shadow-black/10">
        <h2 className="text-sm font-medium text-white">Kalibrasi Sensor Udara</h2>
        <p className="text-xs text-sky-200/75 mt-1 mb-4">
          Jalankan ulang jika alat dipindah ke ruangan lain (butuh 60 detik di udara bersih).
        </p>
        <button
          type="button"
          onClick={onCalibrate}
          disabled={!brokerConnected || isCalibrating || pendingCmd === 'CALIBRATE'}
          className="px-4 py-2 rounded-lg border border-white/20 bg-white/10 hover:bg-white/15 disabled:opacity-40 text-white text-xs font-medium transition cursor-pointer disabled:cursor-not-allowed"
        >
          {pendingCmd === 'CALIBRATE'
            ? 'Mengirim...'
            : isCalibrating
              ? 'Sedang Kalibrasi...'
              : 'Kalibrasi Ulang (60 dtk)'}
        </button>
      </div>
    </div>
  );
}
