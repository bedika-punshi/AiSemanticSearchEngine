import React, { useState, useEffect } from 'react';
import { searchEngineService } from '../services/api';
import { FileText, Calendar, User, Tag, HardDrive, FolderOpen, X, UploadCloud, CheckCircle, AlertTriangle, AlertCircle } from 'lucide-react';

export default function Documents() {
  const [documents, setDocuments] = useState([]);
  const [loading, setLoading] = useState(true);
  const [error, setError] = useState(null);
  const [selectedDoc, setSelectedDoc] = useState(null);

  // Uploading States
  const [dragActive, setDragActive] = useState(false);
  const [uploadFiles, setUploadFiles] = useState([]);
  const [author, setAuthor] = useState('');
  const [category, setCategory] = useState('');
  const [tags, setTags] = useState('');
  const [uploading, setUploading] = useState(false);
  const [uploadResults, setUploadResults] = useState(null);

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

  // Drag and Drop Handlers
  const handleDrag = (e) => {
    e.preventDefault();
    e.stopPropagation();
    if (e.type === "dragenter" || e.type === "dragover") {
      setDragActive(true);
    } else if (e.type === "dragleave") {
      setDragActive(false);
    }
  };

  const handleDrop = (e) => {
    e.preventDefault();
    e.stopPropagation();
    setDragActive(false);
    if (e.dataTransfer.files && e.dataTransfer.files.length > 0) {
      setUploadFiles(Array.from(e.dataTransfer.files));
    }
  };

  const handleFileChange = (e) => {
    if (e.target.files && e.target.files.length > 0) {
      setUploadFiles(Array.from(e.target.files));
    }
  };

  const handleUploadSubmit = async (e) => {
    e.preventDefault();
    if (uploadFiles.length === 0) return;

    const formData = new FormData();
    uploadFiles.forEach((file) => {
      formData.append('files', file);
    });

    if (author) formData.append('author', author);
    if (category) formData.append('category', category);
    if (tags) formData.append('tags', tags);

    try {
      setUploading(true);
      setUploadResults(null);
      const results = await searchEngineService.uploadDocuments(formData);
      setUploadResults(results);
      setUploadFiles([]);
      // Clear inputs
      setAuthor('');
      setCategory('');
      setTags('');
      // Refresh documents grid
      fetchDocuments();
    } catch (err) {
      console.error("Upload failed:", err);
      alert("Error uploading documents. Ensure files are only .txt files and the API is reachable.");
    } finally {
      setUploading(false);
    }
  };

  return (
    <div className="animate-fade-in" style={{ display: 'flex', flexDirection: 'column', gap: '32px', position: 'relative' }}>
      
      {/* Page Header */}
      <div>
        <h1 style={{ fontSize: '2rem', fontFamily: 'var(--font-display)', marginBottom: '8px' }}>Indexed Documents</h1>
        <p style={{ color: 'var(--text-muted)' }}>Upload, catalog, and query files in real time without restarts.</p>
      </div>

      {/* Upload Zone & Metadata Forms */}
      <div style={{
        display: 'grid',
        gridTemplateColumns: 'repeat(auto-fit, minmax(360px, 1fr))',
        gap: '24px'
      }}>
        {/* Upload Form Box */}
        <form onSubmit={handleUploadSubmit} className="glass-panel" style={{ padding: '24px', display: 'flex', flexDirection: 'column', gap: '20px' }}>
          <h3 style={{ fontSize: '1.1rem', color: '#fff', borderBottom: '1px solid var(--panel-border)', paddingBottom: '12px' }}>Ingest New Document</h3>

          {/* Drag & Drop Dropzone */}
          <div
            onDragEnter={handleDrag}
            onDragOver={handleDrag}
            onDragLeave={handleDrag}
            onDrop={handleDrop}
            style={{
              border: `2px dashed ${dragActive ? 'var(--secondary-accent)' : 'var(--panel-border)'}`,
              borderRadius: '12px',
              padding: '30px 20px',
              textAlign: 'center',
              cursor: 'pointer',
              background: dragActive ? 'rgba(6, 182, 212, 0.05)' : 'rgba(0,0,0,0.1)',
              transition: 'var(--transition-smooth)',
              position: 'relative'
            }}
          >
            <input
              type="file"
              multiple
              accept=".txt,.pdf,.docx,.md,.html,.htm,.csv,.cpp,.c,.h,.hpp,.java,.py,.js,.ts,.json,.xml"
              onChange={handleFileChange}
              style={{
                position: 'absolute',
                inset: 0,
                opacity: 0,
                cursor: 'pointer'
              }}
            />
            <UploadCloud size={40} style={{ color: 'var(--text-muted)', marginBottom: '12px' }} />
            <div style={{ fontSize: '0.95rem', fontWeight: 600, color: '#fff', marginBottom: '4px' }}>
              Drag & drop document files here
            </div>
            <div style={{ fontSize: '0.8rem', color: 'var(--text-muted)' }}>
              PDF, DOCX, TXT, MD, HTML, CSV & Source Code supported
            </div>
          </div>

          {/* Selected Files List preview */}
          {uploadFiles.length > 0 && (
            <div style={{ background: 'rgba(255,255,255,0.03)', padding: '12px', borderRadius: '8px', border: '1px solid var(--panel-border)' }}>
              <div style={{ fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '8px', fontWeight: 600 }}>Selected Files:</div>
              <ul style={{ listStyle: 'none', display: 'flex', flexDirection: 'column', gap: '6px' }}>
                {uploadFiles.map((file, idx) => (
                  <li key={idx} style={{ fontSize: '0.85rem', display: 'flex', alignItems: 'center', gap: '8px', color: 'var(--secondary-accent)' }}>
                    <FileText size={14} /> {file.name} ({(file.size / 1024).toFixed(1)} KB)
                  </li>
                ))}
              </ul>
            </div>
          )}

          {/* Form metadata descriptors */}
          <div style={{ display: 'flex', flexDirection: 'column', gap: '12px' }}>
            <div>
              <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>Catalog Author</label>
              <input
                type="text"
                className="input-text"
                placeholder="e.g. Bedika"
                value={author}
                onChange={(e) => setAuthor(e.target.value)}
                style={{ width: '100%', padding: '8px 12px' }}
              />
            </div>
            <div style={{ display: 'grid', gridTemplateColumns: '1fr 1fr', gap: '12px' }}>
              <div>
                <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>Category</label>
                <input
                  type="text"
                  className="input-text"
                  placeholder="e.g. Notes"
                  value={category}
                  onChange={(e) => setCategory(e.target.value)}
                  style={{ width: '100%', padding: '8px 12px' }}
                />
              </div>
              <div>
                <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>Tags (comma split)</label>
                <input
                  type="text"
                  className="input-text"
                  placeholder="e.g. Profile,AI"
                  value={tags}
                  onChange={(e) => setTags(e.target.value)}
                  style={{ width: '100%', padding: '8px 12px' }}
                />
              </div>
            </div>
          </div>

          {/* Submit Ingestion */}
          <button type="submit" className="btn-primary" disabled={uploading || uploadFiles.length === 0} style={{ justifyContent: 'center' }}>
            {uploading ? 'Processing & Vectorizing...' : 'Upload & Index File'}
          </button>
        </form>

        {/* Upload Results Reporting Box */}
        <div className="glass-panel" style={{ padding: '24px', display: 'flex', flexDirection: 'column', gap: '16px' }}>
          <h3 style={{ fontSize: '1.1rem', color: '#fff', borderBottom: '1px solid var(--panel-border)', paddingBottom: '12px' }}>Ingestion Logs</h3>
          
          {!uploadResults && !uploading && (
            <div style={{ display: 'flex', flex: 1, justifyContent: 'center', alignItems: 'center', color: 'var(--text-muted)', fontSize: '0.9rem', textAlign: 'center', padding: '40px' }}>
              Logs are empty. Upload files on the left to see parsing and indexing logs.
            </div>
          )}

          {uploading && (
            <div style={{ display: 'flex', flex: 1, flexDirection: 'column', justifyContent: 'center', alignItems: 'center', gap: '12px', padding: '40px' }}>
              <div style={{ width: '24px', height: '24px', borderRadius: '50%', border: '3px solid var(--primary-accent)', borderTopColor: 'transparent', animation: 'spin 1s linear infinite' }}></div>
              <div style={{ fontSize: '0.9rem', color: 'var(--text-muted)' }}>Calculating content checksum...</div>
            </div>
          )}

          {uploadResults && (
            <div style={{ display: 'flex', flexDirection: 'column', gap: '14px', overflowY: 'auto', maxHeight: '320px' }}>
              {/* Success */}
              {uploadResults.uploaded?.length > 0 && (
                <div>
                  <div style={{ color: 'var(--success)', fontWeight: 600, fontSize: '0.85rem', display: 'flex', alignItems: 'center', gap: '6px', marginBottom: '6px' }}>
                    <CheckCircle size={14} /> Indexed Successfully:
                  </div>
                  <ul style={{ listStyle: 'none', paddingLeft: '20px', display: 'flex', flexDirection: 'column', gap: '4px' }}>
                    {uploadResults.uploaded.map((doc, idx) => (
                      <li key={idx} style={{ fontSize: '0.85rem', color: 'var(--text-main)' }}>
                        {doc.filename} <span style={{ color: 'var(--text-dark)' }}> (Doc ID: {doc.documentId})</span>
                      </li>
                    ))}
                  </ul>
                </div>
              )}

              {/* Skipped */}
              {uploadResults.skipped?.length > 0 && (
                <div>
                  <div style={{ color: 'var(--warning)', fontWeight: 600, fontSize: '0.85rem', display: 'flex', alignItems: 'center', gap: '6px', marginBottom: '6px' }}>
                    <AlertTriangle size={14} /> Skipped (Duplicate Checksum):
                  </div>
                  <ul style={{ listStyle: 'none', paddingLeft: '20px', display: 'flex', flexDirection: 'column', gap: '4px' }}>
                    {uploadResults.skipped.map((doc, idx) => (
                      <li key={idx} style={{ fontSize: '0.85rem', color: 'var(--text-muted)' }}>
                        {doc.filename}
                      </li>
                    ))}
                  </ul>
                </div>
              )}

              {/* Failed */}
              {uploadResults.failed?.length > 0 && (
                <div>
                  <div style={{ color: 'var(--danger)', fontWeight: 600, fontSize: '0.85rem', display: 'flex', alignItems: 'center', gap: '6px', marginBottom: '6px' }}>
                    <AlertCircle size={14} /> Ingestion Failures:
                  </div>
                  <ul style={{ listStyle: 'none', paddingLeft: '20px', display: 'flex', flexDirection: 'column', gap: '4px' }}>
                    {uploadResults.failed.map((doc, idx) => (
                      <li key={idx} style={{ fontSize: '0.85rem', color: 'var(--danger)' }}>
                        {doc.filename}: {doc.status}
                      </li>
                    ))}
                  </ul>
                </div>
              )}
            </div>
          )}
        </div>
      </div>

      {/* Documents Grid */}
      <div>
        <h2 style={{ fontSize: '1.25rem', fontFamily: 'var(--font-display)', marginBottom: '16px' }}>Currently Indexed Grid</h2>
        {loading ? (
          <div style={{ color: 'var(--text-muted)', fontSize: '0.9rem' }}>Refreshing Grid...</div>
        ) : documents.length === 0 ? (
          <div className="glass-panel" style={{ padding: '40px', textAlign: 'center', color: 'var(--text-muted)' }}>
            No documents are currently indexed.
          </div>
        ) : (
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
                    tag && (
                      <span key={idx} style={{
                        fontSize: '0.7rem',
                        background: 'rgba(139, 92, 246, 0.1)',
                        color: 'var(--primary-accent)',
                        padding: '2px 6px',
                        borderRadius: '4px'
                      }}>{tag}</span>
                    )
                  ))}
                </div>

                <div style={{ borderTop: '1px solid var(--panel-border)', paddingTop: '10px', marginTop: '4px', fontSize: '0.75rem', color: 'var(--text-dark)', display: 'flex', justifyContent: 'space-between' }}>
                  <span>{(doc.fileSize / 1024).toFixed(2)} KB</span>
                  <span>{doc.createdAt.split(' ')[0]}</span>
                </div>
              </div>
            ))}
          </div>
        )}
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

              {selectedDoc.checksum && (
                <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                  <CheckCircle size={16} style={{ color: 'var(--text-dark)' }} />
                  <div style={{ flex: 1 }}>
                    <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Content Checksum (DJB2)</span>
                    <div style={{ fontSize: '0.85rem', color: 'var(--text-muted)', fontFamily: 'monospace' }}>{selectedDoc.checksum}</div>
                  </div>
                </div>
              )}

              <div style={{ display: 'flex', gap: '12px', alignItems: 'center' }}>
                <Tag size={16} style={{ color: 'var(--text-dark)' }} />
                <div style={{ flex: 1 }}>
                  <span style={{ fontSize: '0.75rem', color: 'var(--text-muted)' }}>Tags</span>
                  <div style={{ display: 'flex', gap: '6px', flexWrap: 'wrap', marginTop: '4px' }}>
                    {selectedDoc.tags.split(',').map((tag, idx) => (
                      tag && (
                        <span key={idx} style={{
                          fontSize: '0.75rem',
                          background: 'rgba(139, 92, 246, 0.1)',
                          color: 'var(--primary-accent)',
                          padding: '2px 8px',
                          borderRadius: '4px'
                        }}>{tag}</span>
                      )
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

      {/* Spin Animation Keyframe */}
      <style>{`
        @keyframes spin {
          to { transform: rotate(360deg); }
        }
      `}</style>
    </div>
  );
}
