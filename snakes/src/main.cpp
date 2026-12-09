#include <csignal>
#include <cstdlib>
#include <exception>
#include <iostream>
#include "app/Application.hpp"

namespace {
    void onSignal(int) { Application::requestStop(); }
}  

int main(int argc, char** argv) {
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    try {
        Application app(AppSettings::fromArgs(argc, argv));
        return app.run();
    } catch (const std::exception& e) {
        std::cerr << "Error: " << e.what() << "\n";
        return EXIT_FAILURE;
    }
}
