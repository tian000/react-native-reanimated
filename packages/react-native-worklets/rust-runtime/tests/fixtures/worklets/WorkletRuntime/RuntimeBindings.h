#pragma once
#include <functional>
namespace worklets {
struct RuntimeBindings {
  using RequestAnimationFrame = std::function<void(std::function<void(double)>)>;
};
} // namespace worklets
