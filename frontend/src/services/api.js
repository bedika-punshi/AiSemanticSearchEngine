import axios from 'axios';

const api = axios.create({
  baseURL: '/api',
  headers: {
    'Content-Type': 'application/json',
  },
});

export const searchEngineService = {
  // GET /
  getOverview: async () => {
    const response = await api.get('/');
    return response.data;
  },

  // GET /health
  getHealth: async () => {
    const response = await api.get('/health');
    return response.data;
  },

  // GET /search?q=<query>&mode=hybrid|semantic|keyword&limit=&offset=
  search: async (query, options = {}) => {
    const response = await api.get('/search', {
      params: { q: query, ...options },
    });
    return response.data;
  },

  // GET /autocomplete?q=<prefix>
  autocomplete: async (prefix, limit = 8) => {
    const response = await api.get('/autocomplete', { params: { q: prefix, limit } });
    return response.data;
  },

  // GET /documents
  getDocuments: async () => {
    const response = await api.get('/documents');
    return response.data;
  },

  // GET /documents/<id>
  getDocumentById: async (id) => {
    const response = await api.get(`/documents/${id}`);
    return response.data;
  },

  // GET /history
  getHistory: async () => {
    const response = await api.get('/history');
    return response.data;
  },

  // GET /stats
  getStats: async () => {
    const response = await api.get('/stats');
    return response.data;
  },

  // DELETE /documents/<id>
  deleteDocument: async (id) => {
    const response = await api.delete(`/documents/${id}`);
    return response.data;
  },

  // POST /reindex?full=true|false (asynchronous; poll GET /reindex)
  reindex: async (full = false) => {
    const response = await api.post('/reindex', null, { params: { full } });
    return response.data;
  },

  // GET /reindex
  getReindexStatus: async () => {
    const response = await api.get('/reindex');
    return response.data;
  },

  // POST /documents
  uploadDocuments: async (formData) => {
    const response = await api.post('/documents', formData, {
      headers: {
        'Content-Type': 'multipart/form-data',
      },
    });
    return response.data;
  },
};

export default api;
