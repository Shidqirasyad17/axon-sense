import { useState } from 'react';
import {
  ResponsiveContainer,
  LineChart,
  Line,
  XAxis,
  YAxis,
  Tooltip,
  CartesianGrid,
  ReferenceLine,
} from 'recharts';

export function TelemetryChart({ history, config }) {
  const [tab, setTab] = useState('main');

  return (
    <div className="bg-[#0c4a6e]/80 backdrop-blur-md border border-white/15 rounded-xl p-4 sm:p-5 shadow-md shadow-black/10">
      <div className="flex items-center justify-between gap-3 mb-4">
        <h2 className="text-sm font-medium text-white">Grafik Pantauan</h2>

        <div className="inline-flex rounded-lg bg-black/20 p-0.5 text-xs border border-white/10">
          <button
            type="button"
            onClick={() => setTab('main')}
            className={`px-2.5 py-1 rounded-md transition cursor-pointer ${
              tab === 'main'
                ? 'bg-[#DBB000] text-slate-950 font-semibold'
                : 'text-sky-100/80 hover:text-white'
            }`}
          >
            Suhu &amp; Udara
          </button>
          <button
            type="button"
            onClick={() => setTab('humidity')}
            className={`px-2.5 py-1 rounded-md transition cursor-pointer ${
              tab === 'humidity'
                ? 'bg-[#DBB000] text-slate-950 font-semibold'
                : 'text-sky-100/80 hover:text-white'
            }`}
          >
            Kelembapan
          </button>
        </div>
      </div>

      <div className="h-72 w-full">
        {history.length === 0 ? (
          <div className="h-full flex items-center justify-center text-xs text-sky-200/60">
            Menunggu data dari alat...
          </div>
        ) : (
          <ResponsiveContainer width="100%" height="100%">
            {tab === 'main' ? (
              <LineChart data={history} margin={{ top: 6, right: 6, left: -16, bottom: 0 }}>
                <CartesianGrid strokeDasharray="3 3" stroke="rgba(255,255,255,0.1)" />
                <XAxis
                  dataKey="time"
                  stroke="#bae6fd"
                  fontSize={11}
                  tickLine={false}
                  axisLine={false}
                />
                <YAxis
                  yAxisId="left"
                  stroke="#DBB000"
                  fontSize={11}
                  tickLine={false}
                  axisLine={false}
                  domain={[0, 'auto']}
                />
                <YAxis
                  yAxisId="right"
                  orientation="right"
                  stroke="#fda4af"
                  fontSize={11}
                  tickLine={false}
                  axisLine={false}
                  domain={['auto', 'auto']}
                />
                <Tooltip
                  contentStyle={{
                    backgroundColor: '#082f49',
                    borderColor: 'rgba(255,255,255,0.2)',
                    borderRadius: '8px',
                    fontSize: '12px',
                    color: '#ffffff',
                  }}
                />
                <ReferenceLine
                  yAxisId="left"
                  y={config.air_max_pct}
                  stroke="#DBB000"
                  strokeDasharray="4 4"
                  strokeOpacity={0.55}
                />
                <ReferenceLine
                  yAxisId="right"
                  y={config.temp_max}
                  stroke="#fda4af"
                  strokeDasharray="4 4"
                  strokeOpacity={0.55}
                />
                <Line
                  yAxisId="left"
                  type="monotone"
                  dataKey="air_pct"
                  name="Kualitas Udara (%)"
                  stroke="#DBB000"
                  strokeWidth={2}
                  dot={false}
                  isAnimationActive={false}
                />
                <Line
                  yAxisId="right"
                  type="monotone"
                  dataKey="temp"
                  name="Suhu (°C)"
                  stroke="#fda4af"
                  strokeWidth={2}
                  dot={false}
                  isAnimationActive={false}
                />
              </LineChart>
            ) : (
              <LineChart data={history} margin={{ top: 6, right: 8, left: -16, bottom: 0 }}>
                <CartesianGrid strokeDasharray="3 3" stroke="rgba(255,255,255,0.1)" />
                <XAxis
                  dataKey="time"
                  stroke="#bae6fd"
                  fontSize={11}
                  tickLine={false}
                  axisLine={false}
                />
                <YAxis
                  stroke="#7dd3fc"
                  fontSize={11}
                  tickLine={false}
                  axisLine={false}
                  domain={[0, 100]}
                />
                <Tooltip
                  contentStyle={{
                    backgroundColor: '#082f49',
                    borderColor: 'rgba(255,255,255,0.2)',
                    borderRadius: '8px',
                    fontSize: '12px',
                    color: '#ffffff',
                  }}
                />
                <Line
                  type="monotone"
                  dataKey="hum"
                  name="Kelembapan (%)"
                  stroke="#7dd3fc"
                  strokeWidth={2}
                  dot={false}
                  isAnimationActive={false}
                />
              </LineChart>
            )}
          </ResponsiveContainer>
        )}
      </div>
    </div>
  );
}
