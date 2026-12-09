import React, { useEffect, useState } from 'react';
import { searchEngineService } from '../services/api';
import { Search as SearchIcon, Filter, FileText, ChevronRight } from 'lucide-react';

export default function Search() {
  const [query, setQuery] = useState('');
  const [author, setAuthor] = useState('');
  const [category, setCategory] = useState('');
  const [tag, setTag] = useState('');
  const [fileType, setFileType] = useState('');
  const [mode, setMode] = useState('hybrid');
  const [suggestions, setSuggestions] = useState([]);

  const [results, setResults] = useState([]);
  const [loading, setLoading] = useState(false);
  const [searched, setSearched] = useState(false);
  const [error, setError] = useState(null);

  // Autocomplete: ask the backend's trie for completions of the last word typed.
  useEffect(() => {
    const prefix = query.trim();
    if (prefix.length < 2) {
      setSuggestions([]);
      return undefined;
    }
    const timer = setTimeout(async () => {
      try {
        const data = await searchEngineService.autocomplete(prefix, 8);
        setSuggestions(Array.isArray(data) ? data.map((s) => s.text) : []);
      } catch {
        setSuggestions([]);
      }
    }, 150);
    return () => clearTimeout(timer);
  }, [query]);

  const handleSearch = async (e) => {
    e.preventDefault();
    if (!query && !author && !category && !tag && !fileType) return;

    // Build the hybrid query string matching C++ QueryParser syntax
    // e.g. "author:Bedika type:txt c++"
    let hybridQueryParts = [];
    if (author) hybridQueryParts.push(`author:${author}`);
    if (category) hybridQueryParts.push(`category:${category}`);
    if (tag) hybridQueryParts.push(`tag:${tag}`);
    if (fileType) hybridQueryParts.push(`type:${fileType}`);
    if (query) hybridQueryParts.push(query);

    const compiledQuery = hybridQueryParts.join(' ');

    try {
      setLoading(true);
      setError(null);
      const data = await searchEngineService.search(compiledQuery, { mode });
      setResults(data);
      setSearched(true);
    } catch (err) {
      console.error(err);
      setError("An error occurred during search. Please verify that the C++ backend is running.");
    } finally {
      setLoading(false);
    }
  };

  const clearFilters = () => {
    setAuthor('');
    setCategory('');
    setTag('');
    setFileType('');
  };

  return (
    <div className="animate-fade-in" style={{ display: 'flex', flexDirection: 'column', gap: '24px' }}>
      {/* Page Header */}
      <div>
        <h1 style={{ fontSize: '2rem', fontFamily: 'var(--font-display)', marginBottom: '8px' }}>Hybrid Search Engine</h1>
        <p style={{ color: 'var(--text-muted)' }}>Search using full sentences, keywords, or structure queries via metadata filters.</p>
      </div>

      {/* Query Form */}
      <form onSubmit={handleSearch} className="glass-panel" style={{ padding: '24px', display: 'flex', flexDirection: 'column', gap: '20px' }}>
        {/* Search Input Bar */}
        <div style={{ display: 'flex', gap: '12px' }}>
          <div style={{ position: 'relative', flex: 1 }}>
            <SearchIcon size={20} style={{ position: 'absolute', left: '16px', top: '15px', color: 'var(--text-dark)' }} />
            <input
              type="text"
              className="input-text"
              placeholder="Type your search query (e.g. machine learning, vector index...)"
              value={query}
              onChange={(e) => setQuery(e.target.value)}
              list="search-suggestions"
              autoComplete="off"
              style={{ width: '100%', paddingLeft: '48px' }}
            />
            <datalist id="search-suggestions">
              {suggestions.map((s) => (
                <option key={s} value={s} />
              ))}
            </datalist>
          </div>
          <select
            className="input-text"
            value={mode}
            onChange={(e) => setMode(e.target.value)}
            aria-label="Search mode"
            style={{ padding: '8px 12px' }}
          >
            <option value="hybrid">Hybrid</option>
            <option value="semantic">Semantic</option>
            <option value="keyword">Keyword</option>
          </select>
          <button type="submit" className="btn-primary" disabled={loading}>
            {loading ? 'Searching...' : 'Search'}
          </button>
        </div>

        {/* Filters Header */}
        <div style={{ display: 'flex', alignItems: 'center', gap: '8px', borderTop: '1px solid var(--panel-border)', paddingTop: '16px' }}>
          <Filter size={16} style={{ color: 'var(--secondary-accent)' }} />
          <span style={{ fontSize: '0.85rem', fontWeight: 600, color: 'var(--text-main)' }}>Metadata SQL Filters</span>
          <button type="button" onClick={clearFilters} style={{ marginLeft: 'auto', background: 'none', border: 'none', color: 'var(--primary-accent)', fontSize: '0.8rem', cursor: 'pointer' }}>
            Clear Filters
          </button>
        </div>

        {/* Filters Grid */}
        <div style={{
          display: 'grid',
          gridTemplateColumns: 'repeat(auto-fit, minmax(180px, 1fr))',
          gap: '12px'
        }}>
          <div>
            <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>Author</label>
            <input
              type="text"
              className="input-text"
              placeholder="e.g. Bedika"
              value={author}
              onChange={(e) => setAuthor(e.target.value)}
              style={{ width: '100%', padding: '8px 12px' }}
            />
          </div>
          <div>
            <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>Category</label>
            <input
              type="text"
              className="input-text"
              placeholder="e.g. AI, Notes"
              value={category}
              onChange={(e) => setCategory(e.target.value)}
              style={{ width: '100%', padding: '8px 12px' }}
            />
          </div>
          <div>
            <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>Tag</label>
            <input
              type="text"
              className="input-text"
              placeholder="e.g. C++"
              value={tag}
              onChange={(e) => setTag(e.target.value)}
              style={{ width: '100%', padding: '8px 12px' }}
            />
          </div>
          <div>
            <label style={{ display: 'block', fontSize: '0.8rem', color: 'var(--text-muted)', marginBottom: '6px' }}>File Type</label>
            <input
              type="text"
              className="input-text"
              placeholder="e.g. txt"
              value={fileType}
              onChange={(e) => setFileType(e.target.value)}
              style={{ width: '100%', padding: '8px 12px' }}
            />
          </div>
        </div>
      </form>

      {/* Results Section */}
      <div style={{ marginTop: '16px' }}>
        {error && (
          <div className="glass-panel" style={{ padding: '16px', borderLeft: '4px solid var(--danger)', color: 'var(--text-main)' }}>
            {error}
          </div>
        )}

        {searched && !loading && results.length === 0 && (
          <div className="glass-panel" style={{ padding: '40px', textAlign: 'center', color: 'var(--text-muted)' }}>
            No relevant documents found matching your hybrid search.
          </div>
        )}

        {results.length > 0 && (
          <div style={{ display: 'flex', flexDirection: 'column', gap: '16px' }}>
            <h2 style={{ fontSize: '1.2rem', fontFamily: 'var(--font-display)', marginBottom: '4px' }}>Ranked Results</h2>
            {results.map((res, index) => (
              <div key={index} className="glass-panel glow-hover animate-fade-in" style={{
                padding: '20px',
                display: 'flex',
                flexDirection: 'column',
                gap: '12px'
              }}>
                <div style={{ display: 'flex', justifyContent: 'space-between', alignItems: 'center' }}>
                  <div style={{ display: 'flex', alignItems: 'center', gap: '10px' }}>
                    <FileText size={18} style={{ color: 'var(--secondary-accent)' }} />
                    <h3 style={{ fontSize: '1.1rem', color: '#fff' }}>{res.title}</h3>
                    <span style={{
                      fontSize: '0.75rem',
                      background: 'rgba(255,255,255,0.06)',
                      padding: '2px 8px',
                      borderRadius: '4px',
                      color: 'var(--text-muted)'
                    }}>{res.fileType}</span>
                  </div>

                  {/* Similarity Badge */}
                  <div style={{ display: 'flex', alignItems: 'center', gap: '8px' }}>
                    <span style={{ fontSize: '0.85rem', color: 'var(--text-muted)' }}>{res.similarity > 0 ? 'Similarity' : 'Score'}</span>
                    <span style={{
                      fontFamily: 'var(--font-display)',
                      fontWeight: 700,
                      color: 'var(--primary-accent)',
                      fontSize: '1rem',
                      background: 'rgba(139, 92, 246, 0.1)',
                      padding: '4px 10px',
                      borderRadius: '6px'
                    }}>{(res.similarity > 0 ? res.similarity : res.score ?? 0).toFixed(3)}</span>
                  </div>
                </div>

                <div style={{ fontSize: '0.8rem', color: 'var(--text-dark)' }}>{res.filePath}</div>

                {/* Match Snippet */}
                <div style={{
                  background: 'rgba(0, 0, 0, 0.2)',
                  padding: '12px 16px',
                  borderRadius: '8px',
                  borderLeft: '3px solid var(--secondary-accent)',
                  fontSize: '0.9rem',
                  lineHeight: '1.5',
                  color: 'var(--text-main)'
                }}>
                  {res.snippet}
                </div>
              </div>
            ))}
          </div>
        )}
      </div>
    </div>
  );
}
