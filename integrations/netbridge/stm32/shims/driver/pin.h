#pragma once

#include <cstdint>

#if defined(STM32H743xx)
#include "stm32h743xx.h"
#else
#include "stm32f4xx.h"
#endif

class Pin {
public:
    enum class Port : uint8_t { A, B, C, D, E };
    enum class Mode : uint8_t { Input, Output, Alternate, Analog };
    enum class Speed : uint8_t { Low, Medium, High, VeryHigh };
    enum class Pull : uint8_t { None, Up, Down };

    constexpr Pin() = default;
    constexpr Pin(Port port, uint8_t number) : port_(port), number_(number) {}

    Port port() const { return port_; }
    uint8_t number() const { return number_; }

    void configure(Mode mode, Speed speed = Speed::Low, Pull pull = Pull::None) const
    {
        GPIO_TypeDef* const g = gpio(port_);
        const uint32_t pos = 2u * number_;
        g->MODER = (g->MODER & ~(3u << pos)) | (static_cast<uint32_t>(mode) << pos);
        g->OSPEEDR = (g->OSPEEDR & ~(3u << pos)) | (static_cast<uint32_t>(speed) << pos);
        g->PUPDR = (g->PUPDR & ~(3u << pos)) | (static_cast<uint32_t>(pull) << pos);
        g->OTYPER &= ~(1u << number_);
    }

    void configure_af(uint8_t af, Speed speed = Speed::Low,
                      Pull pull = Pull::None) const
    {
        configure(Mode::Alternate, speed, pull);
        GPIO_TypeDef* const g = gpio(port_);
        const uint32_t pos = 4u * (number_ % 8u);
        g->AFR[number_ / 8u] =
            (g->AFR[number_ / 8u] & ~(0xFu << pos)) | ((af & 0xFu) << pos);
    }

    void write(bool high) const
    {
        GPIO_TypeDef* const g = gpio(port_);
        const uint16_t mask = static_cast<uint16_t>(1u << number_);
#if defined(STM32H743xx)
        g->BSRR = high ? static_cast<uint32_t>(mask)
                       : (static_cast<uint32_t>(mask) << 16);
#else
        if (high) {
            g->BSRRL = mask;
        } else {
            g->BSRRH = mask;
        }
#endif
    }

private:
    static GPIO_TypeDef* gpio(Port p)
    {
        switch (p) {
        case Port::A: return GPIOA;
        case Port::B: return GPIOB;
        case Port::C: return GPIOC;
        case Port::D: return GPIOD;
        case Port::E: return GPIOE;
        }
        return GPIOA;
    }

    Port port_ = Port::A;
    uint8_t number_ = 0;
};
