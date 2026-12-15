import { useState } from 'react';
import { useMqtt } from './hooks/useMqtt';
import { Sidebar } from './components/Sidebar';
import { Header } from './components/Header';
import { StatusBanner } from './components/StatusBanner';
import { SensorCards } from './components/SensorCard';
import { TelemetryChart } from './components/TelemetryChart';
import { ConfigPanel } from './components/ConfigPanel';
import { EventLog } from './components/EventLog';

export default function App() {
  const [activeTab, setActiveTab] = useState('overview');
  const [mobileOpen, setMobileOpen] = useState(false);

  const {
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
  } = useMqtt();

  const handleMute = () => sendCommand('MUTE');
  const handleCalibrate = () => sendCommand('CALIBRATE');
  const handleUpdateConfig = (params) => sendCommand('CONFIG', params);

  return (
    <div className="min-h-screen bg-gradient-to-br from-[#0284C7] via-[#0369A1] to-[#075985] text-white flex">
      <Sidebar
        activeTab={activeTab}
        onSelectTab={setActiveTab}
        deviceOnline={deviceOnline}
        mobileOpen={mobileOpen}
        onCloseMobile={() => setMobileOpen(false)}
      />

      <div className="flex-1 min-w-0 flex flex-col">
        <Header
          activeTab={activeTab}
          lastUpdated={lastUpdated}
          onOpenMobile={() => setMobileOpen(true)}
        />

        <main className="flex-1 p-4 sm:p-6 max-w-5xl w-full mx-auto space-y-4">
          {activeTab === 'overview' && (
            <>
              <StatusBanner
                state={telemetry.state}
                calRemaining={telemetry.cal_remaining}
                deviceOnline={deviceOnline}
                hasData={hasData}
                pendingCmd={pendingCmd}
                ackFeedback={ackFeedback}
                onMute={handleMute}
              />
              <SensorCards
                telemetry={telemetry}
                config={config}
                hasData={hasData}
              />
              <TelemetryChart history={history} config={config} />
            </>
          )}

          {activeTab === 'logs' && (
            <EventLog logs={logs} onClear={clearLogs} />
          )}

          {activeTab === 'settings' && (
            <ConfigPanel
              config={config}
              brokerConnected={brokerConnected}
              isCalibrating={telemetry.state === 'CALIBRATING'}
              pendingCmd={pendingCmd}
              ackFeedback={ackFeedback}
              onUpdateConfig={handleUpdateConfig}
              onCalibrate={handleCalibrate}
            />
          )}
        </main>
      </div>
    </div>
  );
}
