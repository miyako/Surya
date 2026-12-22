#pragma once
#include <memory>
#include <string>

namespace surya {
class Sha256 {
public:
    Sha256();
    ~Sha256();
    Sha256(const Sha256&) = delete;
    Sha256& operator=(const Sha256&) = delete;
    void update(const void* data, std::size_t size);
    std::string hex();  // finishes the digest

private:
    struct State;
    std::unique_ptr<State> state_;
};
}  // namespace surya
