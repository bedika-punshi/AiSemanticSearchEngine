import React, { useState } from 'react';
import Sidebar from './components/Sidebar';
import Dashboard from './components/Dashboard';
import Search from './components/Search';
import Documents from './components/Documents';
import History from './components/History';

export default function App() {
  const [activeTab, setActiveTab] = useState('dashboard');

  const renderContent = () => {
    switch (activeTab) {
      case 'dashboard':
        return <Dashboard />;
      case 'search':
        return <Search />;
      case 'documents':
        return <Documents />;
      case 'history':
        return <History />;
      default:
        return <Dashboard />;
    }
  };

  return (
    <div style={{
      display: 'flex',
      minHeight: '100vh',
      gap: '24px',
      padding: '20px',
      maxWidth: '1440px',
      margin: '0 auto'
    }}>
      {/* Navigation Sidebar */}
      <Sidebar activeTab={activeTab} setActiveTab={setActiveTab} />

      {/* Main Panel Content */}
      <main style={{
        flex: 1,
        padding: '12px 8px',
        overflowY: 'auto'
      }}>
        {renderContent()}
      </main>
    </div>
  );
}
