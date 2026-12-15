import { useEffect, useState, useRef, useCallback } from 'react';
import mqtt from 'mqtt';

const BROKER_URL = import.meta.env.VITE_MQTT_URL || 'wss://broker.emqx.io:8084/mqtt';
const MQTT_USER = import.meta.env.VITE_MQTT_USER || '';
const MQTT_PASS = import.meta.env.VITE_MQTT_PASS || '';
const TOPIC_PREFIX = import.meta.env.VITE_TOPIC_PREFIX || 'sidra/axon-sense';
const COMMAND_SECRET = import.meta.env.VITE_COMMAND_SECRET || '';

const OFFLINE_WATCHDOG_MS = 9000; // 3 missed 3-second telemetry packets
const ACK_TIMEOUT_MS = 5000;

export const TOPICS = {
  TELEMETRY: `${TOPIC_PREFIX}/telemetry`,
  COMMAND: `${TOPIC_PREFIX}/command`,
  STATUS: `${TOPIC_PREFIX}/status`,
  CONFIG: `${TOPIC_PREFIX}/config`,
  ACK: `${TOPIC_PREFIX}/ack`,
};

const STATE_LABELS = {
  CALIBRATING: { title: 'Kalibrasi sensor udara dimulai', level: 'info' },
  NORMAL: { title: 'Kondisi kembali aman', level: 'normal' },
  WARNING: { title: 'Peringatan: suhu naik atau kualitas udara menurun', level: 'warning' },
  CRITICAL: { title: 'Bahaya! Alarm aktif', level: 'critical' },
  MUTED: { title: 'Bunyi alarm dimatikan sementara', level: 'muted' },
};

const REJECT_REASONS = {
  invalid_sig: 'tanda tangan tidak cocok',
  expired: 'waktu perintah kedaluwarsa',
  replay: 'perintah duplikat ditolak',
  ntp_unsynced: 'jam alat belum sinkron',
  not_critical: 'alarm sedang tidak berbunyi',
  out_of_bounds: 'nilai melewati batas aman perangkat (maks 60 °C / 95%)',
  wrong_device: 'ID perangkat tidak cocok',
};

function formatTime(epochSec = 0) {
  const date = epochSec > 1700000000 ? new Date(epochSec * 1000) : new Date();
  return date.toLocaleTimeString('id-ID', {
    hour: '2-digit',
    minute: '2-digit',
    second: '2-digit',
  });
}

function randomHexNonce(bytes = 4) {
  const arr = new Uint8Array(bytes);
  crypto.getRandomValues(arr);
  return Array.from(arr, (b) => b.toString(16).padStart(2, '0')).join('');
}

async function computeHmacSha256Hex(secret, message) {
  const encoder = new TextEncoder();
  const key = await crypto.subtle.importKey(
    'raw',
    encoder.encode(secret),
    { name: 'HMAC', hash: 'SHA-256' },
    false,
    ['sign']
  );
  const sigBuf = await crypto.subtle.sign('HMAC', key, encoder.encode(message));
  return Array.from(new Uint8Array(sigBuf), (b) =>
    b.toString(16).padStart(2, '0')
  ).join('');
}

export function useMqtt() {
  const clientRef = useRef(null);
  const deviceIdRef = useRef('');
  const lastStateRef = useRef(null);
  const lastOnlineRef = useRef(null);
  const offlineTimerRef = useRef(null);
  const ackTimerRef = useRef(null);
  const cmdSentAtRef = useRef(0);

  const [brokerConnected, setBrokerConnected] = useState(false);
  const [deviceOnline, setDeviceOnline] = useState(false);
  const [hasData, setHasData] = useState(false);
  const [lastUpdated, setLastUpdated] = useState(null);
  const [pendingCmd, setPendingCmd] = useState(null);
  const [ackFeedback, setAckFeedback] = useState(null);

  const [telemetry, setTelemetry] = useState({
    temp: 0,
    hum: 0,
    air_pct: 0,
    air_baseline: 0,
    temp_rate: 0,
    state: 'CALIBRATING',
    cal_remaining: 0,
    ts: 0,
  });
  const [history, setHistory] = useState([]);
  const [config, setConfig] = useState({
    temp_max: 35.0,
    air_max_pct: 80,
    air_baseline: 0,
  });
  const [logs, setLogs] = useState([]);

  const addLog = useCallback((level, title, detail = '', epochSec = 0) => {
    const entry = {
      id: `${Date.now()}-${Math.random().toString(16).slice(2, 7)}`,
      time: formatTime(epochSec),
      level,
      title,
      detail,
    };
    setLogs((prev) => [entry, ...prev].slice(0, 50));
  }, []);

  const clearLogs = useCallback(() => {
    setLogs([]);
  }, []);

  useEffect(() => {
    const options = {
      clientId: 'AxonSense-Web-' + randomHexNonce(3),
      reconnectPeriod: 3000,
    };
    if (MQTT_USER) {
      options.username = MQTT_USER;
      options.password = MQTT_PASS;
    }

    const client = mqtt.connect(BROKER_URL, options);
    clientRef.current = client;

    client.on('connect', () => {
      setBrokerConnected(true);
      client.subscribe([
        TOPICS.TELEMETRY,
        TOPICS.STATUS,
        TOPICS.CONFIG,
        TOPICS.ACK,
      ]);
    });

    client.on('close', () => {
      setBrokerConnected(false);
    });

    client.on('message', (topic, message) => {
      try {
        const data = JSON.parse(message.toString());

        if (topic === TOPICS.STATUS) {
          const online = Boolean(data.online);
          setDeviceOnline(online);
          if (!online) {
            clearTimeout(offlineTimerRef.current);
          }
          if (lastOnlineRef.current !== null && lastOnlineRef.current !== online) {
            addLog(
              online ? 'info' : 'warning',
              online ? 'Alat terhubung kembali' : 'Alat terputus / mati',
              online ? 'Pemantauan berjalan normal.' : 'Menunggu perangkat menyala kembali.'
            );
          }
          lastOnlineRef.current = online;
        } else if (topic === TOPICS.CONFIG) {
          if (data.device_id) {
            deviceIdRef.current = String(data.device_id);
          }
          setConfig({
            temp_max: Number(data.temp_max ?? 35.0),
            air_max_pct: Number(data.air_max_pct ?? 80),
            air_baseline: Number(data.air_baseline ?? 0),
          });
        } else if (topic === TOPICS.ACK) {
          clearTimeout(ackTimerRef.current);
          setPendingCmd(null);

          const cmd = data.cmd || '';
          const ok = Boolean(data.ok);
          const source = data.source || '';
          const ts = Number(data.ts || 0);
          const latencyMs =
            source === 'web' && cmdSentAtRef.current > 0
              ? Date.now() - cmdSentAtRef.current
              : null;
          if (source === 'web') {
            cmdSentAtRef.current = 0;
          }
          const latencyText = latencyMs !== null ? ` (${latencyMs} ms)` : '';

          if (cmd === 'REALARM') {
            const detail =
              source === 'web_mute_expired'
                ? 'Batas waktu mute dari web (5 menit) telah habis.'
                : 'Suhu atau kualitas udara melewati puncak saat alarm dimatikan.';
            addLog(
              'critical',
              source === 'web_mute_expired'
                ? 'Mute web berakhir — alarm berbunyi kembali'
                : 'Bahaya meningkat! Alarm berbunyi kembali',
              detail,
              ts
            );
          } else if (cmd === 'MUTE' && ok) {
            const label =
              source === 'button'
                ? 'Alarm dimatikan lewat tombol fisik'
                : `Alarm dimatikan lewat web${latencyText}`;
            addLog('muted', label, 'Lampu peringatan tetap menyala hingga ruangan aman (maks 5 mnt dari web).', ts);
            setAckFeedback({ cmd, ok: true, text: `Alarm dimatikan${latencyText}.` });
          } else if (cmd === 'CONFIG' && ok) {
            addLog('info', 'Batas bahaya diperbarui', `Dikonfirmasi oleh alat${latencyText}.`, ts);
            setAckFeedback({ cmd, ok: true, text: `Pengaturan dikonfirmasi${latencyText}.` });
          } else if (cmd === 'CALIBRATE' && ok) {
            const text =
              source === 'system'
                ? 'Kalibrasi sensor udara selesai.'
                : `Kalibrasi ulang 60 detik dimulai${latencyText}.`;
            addLog('info', text, '', ts);
            if (source === 'web') {
              setAckFeedback({ cmd, ok: true, text });
            }
          } else if (!ok) {
            const reasonText = REJECT_REASONS[data.reason] || 'ditolak oleh alat';
            addLog('warning', `Perintah ${cmd} gagal`, `Alasan: ${reasonText}.`, ts);
            setAckFeedback({ cmd, ok: false, text: `Gagal: ${reasonText}.` });
          }

          setTimeout(() => setAckFeedback(null), 4000);
        } else if (topic === TOPICS.TELEMETRY) {
          if (data.device_id) {
            deviceIdRef.current = String(data.device_id);
          }
          const parsed = {
            temp: Number(data.temp),
            hum: Number(data.hum),
            air_pct: Number(data.air_pct ?? 0),
            air_baseline: Number(data.air_baseline ?? 0),
            temp_rate: Number(data.temp_rate ?? 0),
            state: data.state || 'NORMAL',
            cal_remaining: Number(data.cal_remaining ?? 0),
            ts: Number(data.ts ?? 0),
          };

          setTelemetry(parsed);
          setHasData(true);
          setDeviceOnline(true);
          setLastUpdated(Date.now());

          // Reset 9-second offline watchdog
          clearTimeout(offlineTimerRef.current);
          offlineTimerRef.current = setTimeout(() => {
            setDeviceOnline(false);
            if (lastOnlineRef.current !== false) {
              addLog('warning', 'Alat terputus / mati', 'Tidak ada data masuk selama 9 detik.');
              lastOnlineRef.current = false;
            }
          }, OFFLINE_WATCHDOG_MS);

          if (lastOnlineRef.current === false) {
            addLog('info', 'Alat terhubung kembali', 'Data sensor mulai diterima.', parsed.ts);
          }
          lastOnlineRef.current = true;

          if (lastStateRef.current !== parsed.state) {
            const info = STATE_LABELS[parsed.state] || {
              title: `Status berubah ke ${parsed.state}`,
              level: 'info',
            };
            const detail =
              parsed.state === 'CALIBRATING'
                ? 'Mengukur baseline udara ruangan selama 60 detik.'
                : `Suhu ${parsed.temp.toFixed(1)} °C · Udara +${parsed.air_pct.toFixed(0)}% · Kelembapan ${parsed.hum.toFixed(0)}%`;

            if (lastStateRef.current !== null || parsed.state !== 'NORMAL') {
              addLog(info.level, info.title, detail, parsed.ts);
            }
            lastStateRef.current = parsed.state;
          }

          const timeLabel = formatTime(parsed.ts);
          setHistory((prev) => [
            ...prev.slice(-39),
            {
              time: timeLabel,
              temp: parsed.temp,
              hum: parsed.hum,
              air_pct: parsed.air_pct,
              temp_rate: parsed.temp_rate,
              state: parsed.state,
            },
          ]);
        }
      } catch (err) {
        console.error('Gagal membaca pesan MQTT:', err);
      }
    });

    return () => {
      clearTimeout(offlineTimerRef.current);
      clearTimeout(ackTimerRef.current);
      client.end(true);
    };
  }, [addLog]);

  const sendCommand = useCallback(async (action, params = {}) => {
    if (!clientRef.current?.connected) {
      setAckFeedback({ cmd: action, ok: false, text: 'Server belum terhubung.' });
      setTimeout(() => setAckFeedback(null), 3500);
      return false;
    }

    if (!COMMAND_SECRET) {
      setAckFeedback({ cmd: action, ok: false, text: 'Kunci perintah (.env) belum diisi.' });
      setTimeout(() => setAckFeedback(null), 3500);
      return false;
    }

    const deviceId = deviceIdRef.current;
    if (!deviceId) {
      setAckFeedback({ cmd: action, ok: false, text: 'Menunggu ID perangkat dari alat.' });
      setTimeout(() => setAckFeedback(null), 3500);
      return false;
    }

    const ts = Math.floor(Date.now() / 1000);
    const nonce = randomHexNonce(4);
    let canonical;
    const payload = { device_id: deviceId, action, ts, nonce };

    if (action === 'CONFIG') {
      const tempVal = Number(params.temp_max).toFixed(1);
      const airVal = parseInt(params.air_max_pct, 10);
      payload.temp_max = Number(tempVal);
      payload.air_max_pct = airVal;
      canonical = `${deviceId}|CONFIG|${tempVal}|${airVal}|${ts}|${nonce}`;
    } else {
      canonical = `${deviceId}|${action}|${ts}|${nonce}`;
    }

    if (!crypto?.subtle) {
      setAckFeedback({
        cmd: action,
        ok: false,
        text: 'Web Crypto tidak tersedia — buka lewat localhost atau HTTPS.',
      });
      setTimeout(() => setAckFeedback(null), 4500);
      return false;
    }

    const sig = await computeHmacSha256Hex(COMMAND_SECRET, canonical);
    payload.sig = sig;

    setPendingCmd(action);
    cmdSentAtRef.current = Date.now();
    clearTimeout(ackTimerRef.current);
    ackTimerRef.current = setTimeout(() => {
      setPendingCmd(null);
      setAckFeedback({ cmd: action, ok: false, text: 'Alat tidak merespons (timeout).' });
      setTimeout(() => setAckFeedback(null), 4000);
    }, ACK_TIMEOUT_MS);

    clientRef.current.publish(TOPICS.COMMAND, JSON.stringify(payload));
    return true;
  }, []);

  return {
    brokerConnected,
    deviceOnline,
    hasData,
    lastUpdated,
    pendingCmd,
    ackFeedback,
    telemetry,
    history,
    config,
    logs,
    clearLogs,
    sendCommand,
  };
}
