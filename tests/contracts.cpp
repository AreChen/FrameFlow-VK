#include <frameflow/engine.hpp>
#include "resources.hpp"
#include <stdexcept>
#include <iostream>

template<class Error, class Test>
void rejects(Test test) {
    try { test(); }
    catch (const Error&) { return; }
    throw std::logic_error("Expected an exception");
}

int main() try {
    frameflow::Engine engine;
    rejects<std::logic_error>([&]{engine.submit(VK_NULL_HANDLE, 1);});
    rejects<std::out_of_range>([&]{engine.wait(0);});
    rejects<std::invalid_argument>([&]{engine.init({}, {}, {}, {});});
    for (size_t size : {0, 512, 2143231, 2143232, 2143233}) {
        rejects<std::runtime_error>([&]{
            frameflow::detail::loadShaders(std::vector<uint8_t>(size, 0), false, false);
        });
    }
    return 0;
} catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
}
