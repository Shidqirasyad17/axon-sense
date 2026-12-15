import { LayoutGrid, History, Settings, X } from 'lucide-react';

const NAV_ITEMS = [
  { id: 'overview', label: 'Ringkasan', icon: LayoutGrid },
  { id: 'logs', label: 'Riwayat', icon: History },
  { id: 'settings', label: 'Pengaturan', icon: Settings },
];

export function Sidebar({
  activeTab,
  onSelectTab,
  deviceOnline,
  mobileOpen,
  onCloseMobile,
}) {
  const handleNav = (id) => {
    onSelectTab(id);
    onCloseMobile();
  };

  return (
    <>
      {mobileOpen && (
        <div
          onClick={onCloseMobile}
          className="fixed inset-0 z-30 bg-black/40 backdrop-blur-[2px] lg:hidden"
        />
      )}

      <aside
        className={`fixed lg:sticky top-0 left-0 z-40 h-screen w-56 shrink-0 bg-[#082f49]/85 lg:bg-black/15 backdrop-blur-md border-r border-white/15 flex flex-col justify-between transition-transform duration-150 ${
          mobileOpen ? 'translate-x-0' : '-translate-x-full lg:translate-x-0'
        }`}
      >
        <div>
          <div className="h-14 px-5 flex items-center justify-between border-b border-white/15">
            <span className="text-base font-bold tracking-wide text-[#DBB000]">
              AXON SENSE
            </span>
            <button
              type="button"
              onClick={onCloseMobile}
              className="lg:hidden p-1 text-sky-200 hover:text-white cursor-pointer"
              aria-label="Tutup menu"
            >
              <X className="w-4 h-4" />
            </button>
          </div>

          <nav className="p-2.5 space-y-1">
            {NAV_ITEMS.map((item) => {
              const Icon = item.icon;
              const isActive = activeTab === item.id;
              return (
                <button
                  key={item.id}
                  type="button"
                  onClick={() => handleNav(item.id)}
                  className={`w-full flex items-center gap-2.5 px-3 py-2 rounded-lg text-sm transition cursor-pointer ${
                    isActive
                      ? 'bg-white/15 text-[#DBB000] font-semibold'
                      : 'text-sky-100/80 hover:text-white hover:bg-white/10'
                  }`}
                >
                  <Icon className="w-4 h-4" />
                  {item.label}
                </button>
              );
            })}
          </nav>
        </div>

        <div className="px-5 py-4 border-t border-white/15 flex items-center gap-2 text-xs text-sky-100/80">
          <span
            className={`w-2 h-2 rounded-full ${
              deviceOnline ? 'bg-emerald-400' : 'bg-white/35'
            }`}
          />
          <span>{deviceOnline ? 'ESP32 Terhubung' : 'ESP32 Terputus'}</span>
        </div>
      </aside>
    </>
  );
}
