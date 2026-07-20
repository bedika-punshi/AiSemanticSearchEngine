import React, { useState, useEffect } from 'react';
import { searchEngineService } from '../services/api';
import { History as HistoryIcon, Clock, BarChart } from 'lucide-react';

export default function History() {
  const [history, setHistory] = useState([]);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState(null);

  const fetchHistory = async () => {
    try {
      setLoading(true);
      const data = await searchEngineService.getHistory();
      setHistory(data);
      setError(null);
    } catch (err) {
      console.error(err);
      setError("Failed to fetch query history logs. Ensure PostgreSQL is connected and active.");
    } finally {
      setLoading(false);
    }
  };

  useEffect(() => {
    fetchHistory();
  }, []);

  if (loading) {
    return (
      <div style={{ display: 'flex', justifyContent: 'center', alignItems: 'center', height: '100%' }}>
        <div style={{ color: 'var(--text-muted)' }}>Loading history records...</div>
      </div>
    );
  }

  return (
    <div className="animate-fade-in" style={{ display: 'flex', flexDirection: 'column', gap: '24px' }}>
      {/* Page Header */}
      <div>
        <h1 style={{ fontSize: '2rem', fontFamily: 'var(--font-display)', marginBottom: '8px' }}>Search Query History</h1>
        <p style={{ color: 'var(--text-muted)' }}>Audit trail of all executed vector similarity and hybrid queries saved in PostgreSQL.</p>
      </div>

      {error && (
        <div className="glass-panel" style={{ padding: '16px', borderLeft: '4px solid var(--danger)', color: 'var(--text-main)' }}>
          {error}
        </div>
      )}

      {history.length === 0 && !error && (
        <div className="glass-panel" style={{ padding: '40px', textAlign: 'center', color: 'var(--text-muted)' }}>
          No searches have been recorded in the database history logs yet.
        </div>
      )}

      {history.length > 0 && (
        <div className="glass-panel" style={{ overflowX: 'auto', padding: '8px' }}>
          <table style={{
            width: '100%',
            borderCollapse: 'collapse',
            fontFamily: 'var(--font-sans)',
            fontSize: '0.95rem'
          }}>
            <thead>
              <tr style={{ borderBottom: '1px solid var(--panel-border)', textAlign: 'left' }}>
                <th style={{ padding: '16px 20px', color: 'var(--text-muted)', fontWeight: 600 }}>User Query Text</th>
                <th style={{ padding: '16px 20px', color: 'var(--text-muted)', fontWeight: 600, display: 'flex', alignItems: 'center', gap: '6px' }}>
                  <Clock size={14} /> Time Executed
                </th>
                <th style={{ padding: '16px 20px', color: 'var(--text-muted)', fontWeight: 600 }}>
                  <span style={{ display: 'inline-flex', alignItems: 'center', gap: '6px' }}><BarChart size={14} /> Results Matched</span>
                </th>
              </tr>
            </thead>
            <tbody>
              {history.map((entry, index) => (
                <tr key={index} style={{ borderBottom: '1px solid var(--panel-border)', transition: 'var(--transition-smooth)' }} className="glow-hover-row">
                  <td style={{ padding: '16px 20px', color: '#fff', fontFamily: 'var(--font-sans)', fontWeight: 500 }}>
                    {entry.query}
                  </td>
                  <td style={{ padding: '16px 20px', color: 'var(--text-muted)' }}>
                    {entry.searchedAt}
                  </td>
                  <td style={{ padding: '16px 20px' }}>
                    <span style={{
                      background: entry.resultCount > 0 ? 'rgba(16, 185, 129, 0.12)' : 'rgba(239, 68, 68, 0.12)',
                      color: entry.resultCount > 0 ? 'var(--success)' : 'var(--danger)',
                      padding: '4px 10px',
                      borderRadius: '6px',
                      fontWeight: 600,
                      fontSize: '0.85rem'
                    }}>{entry.resultCount} docs</span>
                  </td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
      )}
    </div>
  );
}
