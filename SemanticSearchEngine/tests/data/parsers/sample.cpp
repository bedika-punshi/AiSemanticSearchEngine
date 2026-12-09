// Computes the cosine similarity between two vectors.
#include <cmath>
double cosineSimilarity(const double* a, const double* b, int n) {
    double dot = 0;
    for (int i = 0; i < n; ++i) dot += a[i] * b[i];
    return dot;
}
