import React from 'react';
import { LayoutDashboard, Search, FileText, History, Cpu } from 'lucide-react';

export default function Sidebar({ activeTab, setActiveTab }) {
  const menuItems = [
    { id: 'dashboard', label: 'Dashboard', icon: LayoutDashboard },
    { id: 'search', label: 'Search Engine', icon: Search },
    { id: 'documents', label: 'Documents', icon: FileText },
    { id: 'history', label: 'Search History', icon: History },
  ];

  return (
    <aside className="glass-panel" style={{
      width: '260px',
      height: 'calc(100vh - 40px)',
      position: 'sticky',
      top: '20px',
      display: 'flex',
      flexDirection: 'column',
      padding: '24px 16px',
      gap: '32px',
      zIndex: 10
    }}>
      {/* Brand Title */}
      <div style={{ display: 'flex', alignItems: 'center', gap: '12px', paddingLeft: '8px' }}>
        <div style={{
          background: 'linear-gradient(135deg, var(--primary-accent), var(--secondary-accent))',
          padding: '8px',
          borderRadius: '8px',
          display: 'flex',
          alignItems: 'center',
          justifyContent: 'center',
          boxShadow: '0 4px 12px 0 rgba(139, 92, 246, 0.3)'
        }}>
          <Cpu size={20} color="#fff" />
        </div>
        <div>
          <h2 style={{
            fontSize: '1.2rem',
            color: '#fff',
            fontFamily: 'var(--font-display)',
            fontWeight: 700
          }}>Antigravity</h2>
          <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Semantic Search</span>
        </div>
      </div>

      {/* Nav List */}
      <nav style={{ display: 'flex', flexDirection: 'column', gap: '8px' }}>
        {menuItems.map((item) => {
          const Icon = item.icon;
          const isActive = activeTab === item.id;
          return (
            <button
              key={item.id}
              onClick={() => setActiveTab(item.id)}
              style={{
                display: 'flex',
                alignItems: 'center',
                gap: '12px',
                padding: '12px 16px',
                border: 'none',
                borderRadius: '10px',
                background: isActive ? 'linear-gradient(135deg, rgba(139, 92, 246, 0.15), rgba(6, 182, 212, 0.15))' : 'transparent',
                borderLeft: isActive ? '3px solid var(--primary-accent)' : '3px solid transparent',
                color: isActive ? '#fff' : 'var(--text-muted)',
                fontFamily: 'var(--font-sans)',
                fontSize: '0.95rem',
                fontWeight: isActive ? 600 : 500,
                textAlign: 'left',
                cursor: 'pointer',
                transition: 'var(--transition-smooth)'
              }}
            >
              <Icon size={18} style={{ color: isActive ? 'var(--secondary-accent)' : 'inherit' }} />
              {item.label}
            </button>
          );
        })}
      </nav>

      {/* Footer System Status */}
      <div style={{ marginTop: 'auto', padding: '16px 8px 0 8px', borderTop: '1px solid var(--panel-border)' }}>
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
          <span className="status-dot" style={{ color: 'var(--success)', background: 'var(--success)' }}></span>
          <span style={{ fontSize: '0.8rem', color: 'var(--text-muted)' }}>API Server Online</span>
        </div>
      </div>
    </aside>
  );
}
