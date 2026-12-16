#include <chrono>
#include <cstdlib>
#include <iostream>
#include <random>
#include <string>
#include <string_view>
#include <vector>

int main(int argc, char** argv)
{
    if (argc != 3 || std::string_view{ argv[1] } != "--mode" || std::string_view{ argv[2] } != "safe")
    {
        return 11;
    }

    const char* mode = std::getenv("APP_MODE");
    if (mode == nullptr || std::string_view{ mode } != "safe")
    {
        return 12;
    }

    std::string inputLine;
    if (!std::getline(std::cin, inputLine) || inputLine != "hello from host")
    {
        return 14;
    }

    const auto wallClock = std::chrono::system_clock::now();
    const auto monotonicClock = std::chrono::steady_clock::now();

    std::random_device random;
    static_cast<void>(random());

    if (wallClock.time_since_epoch().count() == 0 || monotonicClock.time_since_epoch().count() == 0)
    {
        return 13;
    }

    const std::vector<int> values{ 1, 2, 3 };
    std::cout << "Hello from NexusWasm: " << values.size() << '\n';
    std::cerr << "stderr works\n";

    return 0;
}
