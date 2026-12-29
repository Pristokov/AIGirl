#include "demo_timeline.hpp"
#include <iostream>
#include <stdexcept>

static void expect(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
int main() {
    aigirl::DemoTimeline demo;
    int character = 0;
    try {
        demo.start({{4, [&] { character = 1; }}, {4, [&] { character = 2; }}}, 0);
        demo.update(0);
        expect(character == 1, "first step missing");
        demo.cancel();
        character = 0;
        demo.update(100);
        expect(character == 0 && !demo.running(), "cancelled action changed character");
        for (int i = 0; i < 1000; ++i) {
            demo.start({{4, [&] { character = 3; }}, {4, [&] { character = 4; }}}, 0);
            demo.update(0);
            demo.cancel();
            demo.start({{1, [&] { character = 5; }}}, 0);
            demo.update(0);
            expect(character == 5, "restart ran stale action");
            demo.update(2);
            expect(!demo.running(), "demo did not complete");
        }
        std::cout << "Demo timeline checks passed\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
