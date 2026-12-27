#include "cogitor/hal/stm32.hpp"

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

GPIO_TypeDef* port_regs(Port port) noexcept
{
    switch (port) {
    case Port::A: return GPIOA;
    case Port::B: return GPIOB;
    case Port::C: return GPIOC;
    case Port::D: return GPIOD;
    case Port::E: return GPIOE;
    case Port::F: return GPIOF;
    case Port::G: return GPIOG;
    case Port::H: return GPIOH;
    case Port::I: return GPIOI;
#if defined(STM32H743xx)
    case Port::J: return GPIOJ;
    case Port::K: return GPIOK;
#endif
    default: return nullptr;
    }
}

void enable_port_clock(Port port) noexcept
{
    const uint32_t bit = 1u << static_cast<uint32_t>(port);
#if defined(STM32H743xx)
    RCC->AHB4ENR |= bit;
    (void)RCC->AHB4ENR;
#else
    RCC->AHB1ENR |= bit;
    (void)RCC->AHB1ENR;
#endif
}

// BSRR is one word: bits 0-15 set the pin, 16-31 reset it. CMSIS device headers
// declare it as a 32-bit field, the legacy vendor header as two 16-bit halves, so
// the writer is instantiated against the header actually supplied: only the taken
// branch is compiled, and the register type must stay dependent for that to hold.
template <class G>
concept WideBsrr = requires (G& g) { g.BSRR; };

template <class G>
void write_bsrr(G* g, uint16_t mask, bool high) noexcept
{
    if constexpr (WideBsrr<G>) {
        g->BSRR = high ? static_cast<uint32_t>(mask)
                       : (static_cast<uint32_t>(mask) << 16);
    } else if (high) {
        g->BSRRL = mask;
    } else {
        g->BSRRH = mask;
    }
}

void set_pin(GPIO_TypeDef* g, uint8_t pin, bool high) noexcept
{
    write_bsrr(g, static_cast<uint16_t>(1u << pin), high);
}

} // namespace

Status GpioPin::begin(bool output, bool initial, Pull pull) noexcept
{
    GPIO_TypeDef* const g = port_regs(port_);
    if (g == nullptr || pin_ > 15u) {
        configured_ = false;
        return Status::InvalidArg;
    }
    enable_port_clock(port_);

    const uint32_t bit = 1u << pin_;
    const uint32_t mode_shift = static_cast<uint32_t>(pin_) * 2u;

    if (output) {
        set_pin(g, pin_, initial);
    }

    g->OTYPER &= ~bit;
    g->OSPEEDR = (g->OSPEEDR & ~(3u << mode_shift)) | (2u << mode_shift);

    g->PUPDR &= ~(3u << mode_shift);
    if (pull == Pull::Up) {
        g->PUPDR |= (1u << mode_shift);
    } else if (pull == Pull::Down) {
        g->PUPDR |= (2u << mode_shift);
    }

    g->MODER = (g->MODER & ~(3u << mode_shift)) | ((output ? 1u : 0u) << mode_shift);

    configured_ = true;
    level_ = output ? initial : false;
    if (!output && pull == Pull::Up) {
        level_ = true;
    }
    return Status::Ok;
}

void GpioPin::write(bool high) noexcept
{
    level_ = high;
    if (!configured_) {
        return;
    }
    GPIO_TypeDef* const g = port_regs(port_);
    if (g != nullptr) {
        set_pin(g, pin_, high);
    }
}

bool GpioPin::read() const noexcept
{
    if (!configured_) {
        return level_;
    }
    const GPIO_TypeDef* const g = port_regs(port_);
    if (g == nullptr) {
        return level_;
    }
    return (g->IDR & (1u << pin_)) != 0u;
}

} // namespace cogitor::hal::stm32
