export function SensorCards({ telemetry, config, hasData }) {
  const temp = Number(telemetry.temp) || 0;
  const hum = Number(telemetry.hum) || 0;
  const airPct = Number(telemetry.air_pct) || 0;
  const rate = Number(telemetry.temp_rate) || 0;
  const isCalibrating = telemetry.state === 'CALIBRATING';

  const cards = [
    {
      label: 'Suhu',
      value: hasData ? `${temp.toFixed(1)} °C` : '—',
      sub: `Batas ${config.temp_max} °C`,
    },
    {
      label: 'Kelembapan',
      value: hasData ? `${hum.toFixed(1)} %` : '—',
      sub: 'Ideal 40–70 %',
    },
    {
      label: 'Kualitas Udara',
      value: !hasData
        ? '—'
        : isCalibrating
          ? 'Kalibrasi...'
          : `+${airPct.toFixed(0)} %`,
      sub: `Batas +${config.air_max_pct} % dari normal`,
    },
    {
      label: 'Perubahan Suhu',
      value: hasData ? `${rate > 0 ? '+' : ''}${rate.toFixed(1)} °C/mnt` : '—',
      sub: 'Waspada ≥ 2 °C/mnt',
    },
  ];

  return (
    <div className="grid grid-cols-2 lg:grid-cols-4 gap-3 sm:gap-4">
      {cards.map((item) => (
        <div
          key={item.label}
          className="bg-[#0c4a6e]/80 backdrop-blur-md border border-white/15 rounded-xl p-4 shadow-md shadow-black/10"
        >
          <div className="text-xs text-sky-200/80">{item.label}</div>
          <div className="mt-2 text-2xl font-semibold tracking-tight text-white tabular-nums">
            {item.value}
          </div>
          <div className="mt-1 text-xs text-sky-200/60">{item.sub}</div>
        </div>
      ))}
    </div>
  );
}
