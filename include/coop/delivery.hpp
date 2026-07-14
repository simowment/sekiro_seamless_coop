#pragma once

#include <cstdint>

namespace coop {

enum class DeliveryClass : std::uint8_t {
    unknown = 0,
    unreliable = 1,
    reliable_ordered = 2,
};

constexpr bool is_send_delivery_class(DeliveryClass delivery) noexcept {
    return delivery == DeliveryClass::unreliable ||
           delivery == DeliveryClass::reliable_ordered;
}

}  // namespace coop
