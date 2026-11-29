#include "core/ecs.hpp"
#include "components/transform.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace commons;
using clock_type = std::chrono::steady_clock;

namespace {
struct stress_component : component {
    static constexpr mask mask = COMPONENTE_PROPRIEDADES;
    std::uint32_t value{};
    explicit stress_component(std::uint32_t value) : value(value) {}
};

double milliseconds(clock_type::time_point begin, clock_type::time_point end) {
    return std::chrono::duration<double, std::milli>(end - begin).count();
}

struct measurement {
    double create_ms{};
    double add_ms{};
    double lookup_ms{};
    double iteration_ms{};
    double remove_ms{};
};

measurement run(std::uint32_t count) {
    auto registry = std::make_shared<ecs>();
    measurement result;

    std::vector<entity> entities;
    entities.reserve(count);

    auto begin = clock_type::now();
    for (std::uint32_t i = 0; i < count; ++i)
        entities.push_back(registry->create());
    result.create_ms = milliseconds(begin, clock_type::now());

    begin = clock_type::now();
    for (std::uint32_t i = 0; i < count; ++i)
        registry->add<stress_component>(entities[i], i);
    result.add_ms = milliseconds(begin, clock_type::now());

    begin = clock_type::now();
    std::uint32_t lookup_total = 0;
    for (const auto& object : entities) {
        if (registry->has<stress_component>(object.id))
            lookup_total += registry->get<stress_component>(object.id)->value;
    }
    result.lookup_ms = milliseconds(begin, clock_type::now());
    if (lookup_total == 0)
        lookup_total = 1;

    begin = clock_type::now();
    std::uint32_t iteration_count = 0;
    for (int frame = 0; frame < 100; ++frame) {
        registry->cada<stress_component, transform>(
            [&](std::uint32_t) { ++iteration_count; });
    }
    result.iteration_ms = milliseconds(begin, clock_type::now());

    begin = clock_type::now();
    for (const auto& object : entities)
        registry->remove(object.id);
    result.remove_ms = milliseconds(begin, clock_type::now());

    if (!registry->validate_invariants() || iteration_count != count * 100)
        throw std::runtime_error("ECS benchmark invariant failure");
    return result;
}

double median(std::vector<double> values) {
    std::sort(values.begin(), values.end());
    return values[values.size() / 2];
}
}

int main(int argc, char** argv) {
    int repetitions = 3;
    if (argc == 2)
        repetitions = std::max(1, std::atoi(argv[1]));

    const std::vector<std::uint32_t> counts{100, 1000, 10000, 100000};
    std::cout << "entities,create_ms,add_ms,lookup_ms,iteration_100x_ms,remove_ms\n";
    std::cout << std::fixed << std::setprecision(3);
    for (const auto count : counts) {
        std::vector<measurement> results;
        results.reserve(repetitions);
        for (int repetition = 0; repetition < repetitions; ++repetition)
            results.push_back(run(count));

        auto sample = [&](double measurement::*field) {
            std::vector<double> values;
            values.reserve(results.size());
            for (const auto& result : results)
                values.push_back(result.*field);
            return median(values);
        };
        std::cout << count << ',' << sample(&measurement::create_ms)
                  << ',' << sample(&measurement::add_ms)
                  << ',' << sample(&measurement::lookup_ms)
                  << ',' << sample(&measurement::iteration_ms)
                  << ',' << sample(&measurement::remove_ms) << '\n';
    }
}
