#pragma once

#include <memory>
#include <string>

class Application;
class FileWatcher;

// REST API over the Application services (Crow). Endpoints are listed by GET /
// and documented in README.md.
class ApiServer
{
public:
    ApiServer(Application& app, FileWatcher* watcher);
    ~ApiServer();

    // Blocks running the HTTP event loop until stop() is called (e.g. by a signal).
    void run(int port, int threads);
    void stop();

    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};
