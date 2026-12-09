import React, { useState, useEffect } from 'react';
import { searchEngineService } from '../services/api';
import { ShieldCheck, Database, Layers, BarChart2, Activity, HelpCircle } from 'lucide-react';

export default function Dashboard() {
  const [health, setHealth] = useState(null);
  const [stats, setStats] = useState(null);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState(null);

  const fetchDashboardData = async () => {
    try {
      setLoading(true);
      const [healthData, statsData] = await Promise.all([
        searchEngineService.getHealth(),
        searchEngineService.getStats()
      ]);
      setHealth(healthData);
      setStats(statsData);
      setError(null);
    } catch (err) {
      console.error("Dashboard error:", err);
      setError("Failed to fetch dashboard metrics. Please verify the backend C++ REST API server is running on port 8080.");
    } finally {
      setLoading(false);
    }
  };

  useEffect(() => {
    fetchDashboardData();
  }, []);

  if (loading) {
    return (
      <div style={{ display: 'flex', justifyContent: 'center', alignItems: 'center', height: '100%' }}>
        <div style={{ color: 'var(--text-muted)', fontSize: '1.1rem' }}>Loading system statistics...</div>
      </div>
    );
  }

  if (error) {
    return (
      <div className="glass-panel" style={{ padding: '24px', borderLeft: '4px solid var(--danger)' }}>
        <h3 style={{ color: 'var(--danger)', marginBottom: '8px' }}>System offline</h3>
        <p style={{ color: 'var(--text-muted)' }}>{error}</p>
        <button onClick={fetchDashboardData} className="btn-secondary" style={{ marginTop: '16px' }}>Retry Connection</button>
      </div>
    );
  }

  return (
    <div className="animate-fade-in" style={{ display: 'flex', flexDirection: 'column', gap: '32px' }}>
      {/* Page Header */}
      <div>
        <h1 style={{ fontSize: '2rem', fontFamily: 'var(--font-display)', marginBottom: '8px' }}>System Overview</h1>
        <p style={{ color: 'var(--text-muted)' }}>Monitor database statuses, vector indexing pipelines, and query counts in real time.</p>
      </div>

      {/* Overview Cards Row */}
      <div style={{
        display: 'grid',
        gridTemplateColumns: 'repeat(auto-fit, minmax(280px, 1fr))',
        gap: '20px'
      }}>
        {/* PostgreSQL Connection Card */}
        <div className="glass-panel glow-hover" style={{ padding: '24px', display: 'flex', gap: '20px', alignItems: 'center' }}>
          <div style={{
            background: 'rgba(6, 182, 212, 0.1)',
            padding: '16px',
            borderRadius: '12px',
            color: 'var(--secondary-accent)'
          }}>
            <Database size={28} />
          </div>
          <div>
            <span style={{ fontSize: '0.85rem', color: 'var(--text-muted)' }}>PostgreSQL Database</span>
            <h3 style={{ fontSize: '1.5rem', marginTop: '4px', color: health?.database === 'Connected' ? 'var(--success)' : 'var(--danger)' }}>
              {health?.database || 'Offline'}
            </h3>
          </div>
        </div>

        {/* FAISS Index Card */}
        <div className="glass-panel glow-hover" style={{ padding: '24px', display: 'flex', gap: '20px', alignItems: 'center' }}>
          <div style={{
            background: 'rgba(139, 92, 246, 0.1)',
            padding: '16px',
            borderRadius: '12px',
            color: 'var(--primary-accent)'
          }}>
            <Layers size={28} />
          </div>
          <div>
            <span style={{ fontSize: '0.85rem', color: 'var(--text-muted)' }}>FAISS Vector Index</span>
            <h3 style={{ fontSize: '1.5rem', marginTop: '4px', color: health?.faiss === 'Loaded' ? 'var(--success)' : 'var(--warning)' }}>
              {health?.faiss || 'Unloaded'}
            </h3>
          </div>
        </div>

        {/* Total Indexed Documents Card */}
        <div className="glass-panel glow-hover" style={{ padding: '24px', display: 'flex', gap: '20px', alignItems: 'center' }}>
          <div style={{
            background: 'rgba(16, 185, 129, 0.1)',
            padding: '16px',
            borderRadius: '12px',
            color: 'var(--success)'
          }}>
            <ShieldCheck size={28} />
          </div>
          <div>
            <span style={{ fontSize: '0.85rem', color: 'var(--text-muted)' }}>Indexed Documents</span>
            <h3 style={{ fontSize: '1.5rem', marginTop: '4px' }}>{stats?.totalDocuments ?? 0}</h3>
          </div>
        </div>
      </div>

      {/* Query Stats */}
      <div style={{
        display: 'grid',
        gridTemplateColumns: 'repeat(auto-fit, minmax(400px, 1fr))',
        gap: '20px'
      }}>
        {/* PostgreSQL Query Stats */}
        <div className="glass-panel" style={{ padding: '24px' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px', marginBottom: '20px' }}>
            <BarChart2 size={20} style={{ color: 'var(--primary-accent)' }} />
            <h3 style={{ fontSize: '1.1rem' }}>PostgreSQL Metrics</h3>
          </div>
          
          <div style={{ display: 'flex', flexDirection: 'column', gap: '16px' }}>
            <div style={{ display: 'flex', justifyContent: 'space-between', paddingBottom: '12px', borderBottom: '1px solid var(--panel-border)' }}>
              <span style={{ color: 'var(--text-muted)' }}>Total Searches Run</span>
              <span style={{ fontWeight: 600 }}>{stats?.totalQueries ?? 0}</span>
            </div>
            <div style={{ display: 'flex', justifyContent: 'space-between', paddingBottom: '12px', borderBottom: '1px solid var(--panel-border)' }}>
              <span style={{ color: 'var(--text-muted)' }}>Average Matching Results</span>
              <span style={{ fontWeight: 600 }}>{(stats?.averageResultCount ?? 0.0).toFixed(1)}</span>
            </div>
          </div>
        </div>

        {/* Server Status Details */}
        <div className="glass-panel" style={{ padding: '24px' }}>
          <div style={{ display: 'flex', alignItems: 'center', gap: '8px', marginBottom: '20px' }}>
            <Activity size={20} style={{ color: 'var(--secondary-accent)' }} />
            <h3 style={{ fontSize: '1.1rem' }}>Services Status</h3>
          </div>
          
          <div style={{ display: 'flex', flexDirection: 'column', gap: '16px' }}>
            <div style={{ display: 'flex', justifyContent: 'space-between', paddingBottom: '12px', borderBottom: '1px solid var(--panel-border)' }}>
              <span style={{ color: 'var(--text-muted)' }}>Web API Server Status</span>
              <span style={{ color: 'var(--success)', fontWeight: 600 }}>Running</span>
            </div>
            <div style={{ display: 'flex', justifyContent: 'space-between', paddingBottom: '12px', borderBottom: '1px solid var(--panel-border)' }}>
              <span style={{ color: 'var(--text-muted)' }}>ONNX Embedding Model</span>
              <span style={{ color: 'var(--success)', fontWeight: 600 }}>Loaded (384 Dimensions)</span>
            </div>
            <div style={{ display: 'flex', justifyContent: 'space-between', paddingBottom: '12px', borderBottom: '1px solid var(--panel-border)' }}>
              <span style={{ color: 'var(--text-muted)' }}>Directory Monitor</span>
              <span style={{ 
                color: health?.indexingStatus === 'Idle' ? 'var(--text-muted)' : 'var(--secondary-accent)',
                fontWeight: 600 
              }}>{health?.indexingStatus || 'Idle'}</span>
            </div>
          </div>
        </div>
      </div>
    </div>
  );
}
