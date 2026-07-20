import React, { useState, useEffect } from 'react';
import { searchEngineService } from '../services/api';
import { FileText, Calendar, User, Tag, HardDrive, FolderOpen, X } from 'lucide-react';

export default function Documents() {
  const [documents, setDocuments] = useState([]);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState(null);
  const [selectedDoc, setSelectedDoc] = useState(null);

  const fetchDocuments = async () => {
    try {
      setLoading(true);
      const data = await searchEngineService.getDocuments();
      setDocuments(data);
      setError(null);
    } catch (err) {
      console.error(err);
      setError("Failed to fetch documents. Please verify the backend C++ server is running.");
    } finally {
      setLoading(false);
    }
  };

  useEffect(() => {
    fetchDocuments();
  }, []);

  if (loading) {
    return (
      <div style={{ display: 'flex', justifyContent: 'center', alignItems: 'center', height: '100%' }}>
        <div style={{ color: 'var(--text-muted)' }}>Loading documents...</div>
      </div>
    );
  }

  return (
    <div className="animate-fade-in" style={{ display: 'flex', flexDirection: 'column', gap: '24px', position: 'relative' }}>
      {/* Page Header */}
      <div>
        <h1 style={{ fontSize: '2rem', fontFamily: 'var(--font-display)', marginBottom: '8px' }}>Indexed Documents</h1>
        <p style={{ color: 'var(--text-muted)' }}>Browse all files currently registered and indexed in the vector space.</p>
      </div>

      {error && (
        <div className="glass-panel" style={{ padding: '16px', borderLeft: '4px solid var(--danger)', color: 'var(--text-main)' }}>
          {error}
        </div>
      )}

      {documents.length === 0 && !error && (
        <div className="glass-panel" style={{ padding: '40px', textAlign: 'center', color: 'var(--text-muted)' }}>
          No documents are currently indexed. Place text files in your data/documents folder and run scanner.
        </div>
      )}

      {/* Documents Grid */}
      <div style={{
        display: 'grid',
        gridTemplateColumns: 'repeat(auto-fill, minmax(280px, 1fr))',
        gap: '20px'
      }}>
        {documents.map((doc) => (
          <div
            key={doc.id}
            onClick={() => setSelectedDoc(doc)}
            className="glass-panel glow-hover animate-fade-in"
            style={{
              padding: '20px',
              cursor: 'pointer',
              display: 'flex',
              flexDirection: 'column',
              gap: '12px'
            }}
          >
            <div style={{ display: 'flex', alignItems: 'center', gap: '10px' }}>
              <FileText size={18} style={{ color: 'var(--secondary-accent)' }} />
              <h3 style={{ fontSize: '1.05rem', color: '#fff', textOverflow: 'ellipsis', overflow: 'hidden', whiteSpace: 'nowrap' }}>
                {doc.title}
              </h3>
            </div>
            
            <div style={{ fontSize: '0.8rem', color: 'var(--text-muted)' }}>
              Category: <span style={{ color: '#fff' }}>{doc.category}</span>
            </div>

            <div style={{ display: 'flex', gap: '6px', overflow: 'hidden' }}>
              {doc.tags.split(',').map((tag, idx) => (
                <span key={idx} style={{
                  fontSize: '0.7rem',
                  background: 'rgba(139, 92, 246, 0.1)',
                  color: 'var(--primary-accent)',
                  padding: '2px 6px',
                  borderRadius: '4px'
                }}>{tag}</span>
              ))}
            </div>

            <div style={{ borderTop: '1px solid var(--panel-border)', paddingTop: '10px', marginTop: '4px', fontSize: '0.75rem', color: 'var(--text-dark)', display: 'flex', justifyContent: 'space-between' }}>
              <span>{(doc.fileSize / 1024).toFixed(2)} KB</span>
              <span>{doc.createdAt.split(' ')[0]}</span>
            </div>
          </div>
        ))}
      </div>

      {/* Document Details Modal */}
      {selectedDoc && (
        <div style={{
          position: 'fixed',
          inset: 0,
          background: 'rgba(0,0,0,0.6)',
          backdropFilter: 'blur(4px)',
          display: 'flex',
          justifyContent: 'center',
          alignItems: 'center',
          zIndex: 100,
          padding: '20px'
        }}>
          <div className="glass-panel animate-fade-in" style={{
            width: '100%',
            maxWidth: '540px',
            background: 'var(--bg-gradient-start)',
            border: '1px solid rgba(255,255,255,0.15)',
            boxShadow: '0 20px 50px rgba(0,0,0,0.7)',
            padding: '28px',
            position: 'relative',
            display: 'flex',
            flexDirection: 'column',
            gap: '20px'
          }}>
            {/* Modal Header */}
            <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
              <div style={{ display: 'flex', alignItems: 'center', gap: '10px' }}>
                <FolderOpen size={20} style={{ color: 'var(--secondary-accent)' }} />
                <h3 style={{ fontSize: '1.25rem', color: '#fff' }}>Document Metadata</h3>
              </div>
              <button onClick={() => setSelectedDoc(null)} style={{ background: 'none', border: 'none', color: 'var(--text-muted)', cursor: 'pointer' }}>
                <X size={20} />
              </button>
            </div>

            {/* Metadata Fields */}
            <div style={{ display: 'flex', flexDirection: 'column', gap: '16px', marginTop: '8px' }}>
              <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                <FileText size={16} style={{ color: 'var(--text-dark)' }} />
                <div style={{ flex: 1 }}>
                  <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Title / Filename</span>
                  <div style={{ fontSize: '0.95rem', color: '#fff', fontWeight: 500 }}>{selectedDoc.title}</div>
                </div>
              </div>

              <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                <User size={16} style={{ color: 'var(--text-dark)' }} />
                <div style={{ flex: 1 }}>
                  <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Author</span>
                  <div style={{ fontSize: '0.95rem', color: '#fff' }}>{selectedDoc.author}</div>
                </div>
              </div>

              <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                <Calendar size={16} style={{ color: 'var(--text-dark)' }} />
                <div style={{ flex: 1 }}>
                  <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Date Created</span>
                  <div style={{ fontSize: '0.95rem', color: '#fff' }}>{selectedDoc.createdAt}</div>
                </div>
              </div>

              <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                <HardDrive size={16} style={{ color: 'var(--text-dark)' }} />
                <div style={{ flex: 1 }}>
                  <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>File Path / Size</span>
                  <div style={{ fontSize: '0.85rem', color: 'var(--text-muted)' }}>{selectedDoc.filePath}</div>
                  <div style={{ fontSize: '0.9rem', color: '#fff', marginTop: '2px' }}>{selectedDoc.fileSize} Bytes</div>
                </div>
              </div>

              <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                <Tag size={16} style={{ color: 'var(--text-dark)' }} />
                <div style={{ flex: 1 }}>
                  <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Tags</span>
                  <div style={{ display: 'flex', gap: '6px', flexWrap: 'wrap', marginTop: '4px' }}>
                    {selectedDoc.tags.split(',').map((tag, idx) => (
                      <span key={idx} style={{
                        fontSize: '0.75rem',
                        background: 'rgba(139, 92, 246, 0.1)',
                        color: 'var(--primary-accent)',
                        padding: '2px 8px',
                        borderRadius: '4px'
                      }}>{tag}</span>
                    ))}
                  </div>
                </div>
              </div>
            </div>

            {/* Footer */}
            <div style={{ marginTop: '16px', display: 'flex', justifyContent: 'flex-end' }}>
              <button onClick={() => setSelectedDoc(null)} className="btn-secondary">Close Details</button>
            </div>
          </div>
        </div>
      )}
    </div>
  );
}
