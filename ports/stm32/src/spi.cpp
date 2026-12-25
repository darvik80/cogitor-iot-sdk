#include "cogitor/hal/stm32.hpp"

#include "chip.hpp"

namespace cogitor::hal::stm32 {

namespace {

constexpr uint32_t kSpiSpinLimit = 2000000u;

#if defined(STM32H743xx)

SPI_TypeDef* resolve_spi(Spi::Instance inst) noexcept
{
    switch (inst) {
    case Spi::Instance::Spi1:
        RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
        (void)RCC->APB2ENR;
        return SPI1;
    case Spi::Instance::Spi2:
        RCC->APB1LENR |= RCC_APB1LENR_SPI2EN;
        (void)RCC->APB1LENR;
        return SPI2;
    case Spi::Instance::Spi3:
        RCC->APB1LENR |= RCC_APB1LENR_SPI3EN;
        (void)RCC->APB1LENR;
        return SPI3;
    case Spi::Instance::Spi4:
        RCC->APB2ENR |= RCC_APB2ENR_SPI4EN;
        (void)RCC->APB2ENR;
        return SPI4;
    case Spi::Instance::Spi5:
        RCC->APB2ENR |= RCC_APB2ENR_SPI5EN;
        (void)RCC->APB2ENR;
        return SPI5;
    case Spi::Instance::Spi6:
        RCC->APB4ENR |= RCC_APB4ENR_SPI6EN;
        (void)RCC->APB4ENR;
        return SPI6;
    }
    return nullptr;
}

bool baud_div(uint32_t pclk_hz, uint32_t clock_hz, uint32_t& br) noexcept
{
    if (pclk_hz == 0u || clock_hz == 0u) {
        return false;
    }
    for (uint32_t i = 0; i < 8u; ++i) {
        if ((pclk_hz >> (i + 1u)) <= clock_hz) {
            br = i;
            return true;
        }
    }
    return false;
}

#else

SPI_TypeDef* resolve_spi(Spi::Instance inst) noexcept
{
    switch (inst) {
    case Spi::Instance::Spi1:
        RCC->APB2ENR |= RCC_APB2ENR_SPI1EN;
        (void)RCC->APB2ENR;
        return SPI1;
    case Spi::Instance::Spi2:
        RCC->APB1ENR |= RCC_APB1ENR_SPI2EN;
        (void)RCC->APB1ENR;
        return SPI2;
    case Spi::Instance::Spi3:
        RCC->APB1ENR |= RCC_APB1ENR_SPI3EN;
        (void)RCC->APB1ENR;
        return SPI3;
    case Spi::Instance::Spi4:
    case Spi::Instance::Spi5:
    case Spi::Instance::Spi6:
        return nullptr;
    }
    return nullptr;
}

bool baud_div(uint32_t pclk_hz, uint32_t clock_hz, uint32_t& br) noexcept
{
    if (pclk_hz == 0u || clock_hz == 0u) {
        return false;
    }
    for (uint32_t i = 0; i < 8u; ++i) {
        if ((pclk_hz >> (i + 1u)) <= clock_hz) {
            br = i;
            return true;
        }
    }
    return false;
}

#endif

} // namespace

Status Spi::begin(const SpiConfig& cfg)
{
    started_ = false;
    if (static_cast<uint8_t>(cfg.mode) > 3u) {
        return Status::InvalidArg;
    }
    uint32_t br = 0;
    if (!baud_div(pclk_hz_, cfg.clock_hz, br)) {
        return Status::InvalidArg;
    }
    SPI_TypeDef* spi = resolve_spi(instance_);
    if (spi == nullptr) {
        return Status::Unsupported;
    }

#if defined(STM32H743xx)
    spi->CR1 &= ~SPI_CR1_SPE;
    spi->CR1 = 0;
    spi->CR2 = 0;
    spi->IER = 0;
    uint32_t cfg1 = (7u << SPI_CFG1_DSIZE_Pos) | (br << SPI_CFG1_MBR_Pos);
    uint32_t cfg2 = SPI_CFG2_MASTER | SPI_CFG2_SSM;
    if ((static_cast<uint8_t>(cfg.mode) & 1u) != 0u) {
        cfg2 |= SPI_CFG2_CPHA;
    }
    if ((static_cast<uint8_t>(cfg.mode) & 2u) != 0u) {
        cfg2 |= SPI_CFG2_CPOL;
    }
    if (cfg.lsb_first) {
        cfg2 |= SPI_CFG2_LSBFRST;
    }
    spi->CFG1 = cfg1;
    spi->CFG2 = cfg2;
    spi->IFCR = SPI_IFCR_EOTC | SPI_IFCR_TXTFC | SPI_IFCR_UDRC | SPI_IFCR_OVRC;
    // SSI keeps the internal slave-select high while SSM=1.
    spi->CR1 = SPI_CR1_SSI | SPI_CR1_SPE;
#else
    spi->CR1 &= static_cast<uint16_t>(~SPI_CR1_SPE);
    spi->CR2 = 0;
    uint16_t cr1 = static_cast<uint16_t>(SPI_CR1_MSTR | SPI_CR1_SSM | SPI_CR1_SSI);
    if ((static_cast<uint8_t>(cfg.mode) & 1u) != 0u) {
        cr1 = static_cast<uint16_t>(cr1 | SPI_CR1_CPHA);
    }
    if ((static_cast<uint8_t>(cfg.mode) & 2u) != 0u) {
        cr1 = static_cast<uint16_t>(cr1 | SPI_CR1_CPOL);
    }
    if (cfg.lsb_first) {
        cr1 = static_cast<uint16_t>(cr1 | SPI_CR1_LSBFIRST);
    }
    cr1 = static_cast<uint16_t>(cr1 | static_cast<uint16_t>(br << 3));
    (void)spi->DR;
    (void)spi->SR;
    spi->CR1 = static_cast<uint16_t>(cr1 | SPI_CR1_SPE);
#endif
    started_ = true;
    return Status::Ok;
}

Status Spi::transfer(std::span<const uint8_t> tx, std::span<uint8_t> rx)
{
    if (!started_) {
        return Status::Closed;
    }
    if (tx.empty() && rx.empty()) {
        return Status::Ok;
    }
    if (!tx.empty() && !rx.empty() && tx.size() != rx.size()) {
        return Status::InvalidArg;
    }
    SPI_TypeDef* spi = resolve_spi(instance_);
    if (spi == nullptr) {
        return Status::Unsupported;
    }

#if defined(STM32H743xx)
    constexpr uint32_t kIfcrAll = SPI_IFCR_EOTC | SPI_IFCR_TXTFC | SPI_IFCR_UDRC | SPI_IFCR_OVRC;
    size_t tx_off = 0;
    size_t rx_off = 0;
    const size_t total = tx.size() > rx.size() ? tx.size() : rx.size();
    size_t done = 0;
    while (done < total) {
        const size_t remaining = total - done;
        const uint32_t chunk = remaining > 0xFFFFu ? 0xFFFFu : static_cast<uint32_t>(remaining);
        spi->IFCR = kIfcrAll;
        spi->CR2 = chunk;
        spi->CR1 |= SPI_CR1_CSTART;
        for (uint32_t i = 0; i < chunk; ++i) {
            uint32_t spins = kSpiSpinLimit;
            while ((spi->SR & SPI_SR_TXP) == 0u) {
                if ((spi->SR & (SPI_SR_OVR | SPI_SR_UDR)) != 0u) {
                    spi->IFCR = kIfcrAll;
                    return Status::IoError;
                }
                if (--spins == 0u) {
                    return Status::IoError;
                }
            }
            const uint8_t out = tx_off < tx.size() ? tx[tx_off++] : 0xFFu;
            spi->TXDR = out;

            spins = kSpiSpinLimit;
            while ((spi->SR & SPI_SR_RXP) == 0u) {
                if ((spi->SR & (SPI_SR_OVR | SPI_SR_UDR)) != 0u) {
                    spi->IFCR = kIfcrAll;
                    return Status::IoError;
                }
                if (--spins == 0u) {
                    return Status::IoError;
                }
            }
            const uint8_t in = static_cast<uint8_t>(spi->RXDR);
            if (rx_off < rx.size()) {
                rx[rx_off++] = in;
            }
        }
        uint32_t spins = kSpiSpinLimit;
        while ((spi->SR & SPI_SR_EOT) == 0u) {
            if ((spi->SR & (SPI_SR_OVR | SPI_SR_UDR)) != 0u) {
                spi->IFCR = kIfcrAll;
                return Status::IoError;
            }
            if (--spins == 0u) {
                return Status::IoError;
            }
        }
        spi->IFCR = kIfcrAll;
        done += chunk;
    }
    return Status::Ok;
#else
    const size_t frames = tx.size() > rx.size() ? tx.size() : rx.size();
    for (size_t i = 0; i < frames; ++i) {
        uint32_t spins = kSpiSpinLimit;
        while ((spi->SR & SPI_SR_TXE) == 0u) {
            if (--spins == 0u) {
                return Status::IoError;
            }
        }
        const uint8_t out = i < tx.size() ? tx[i] : 0xFFu;
        *reinterpret_cast<volatile uint8_t*>(&spi->DR) = out;
        spins = kSpiSpinLimit;
        while ((spi->SR & SPI_SR_RXNE) == 0u) {
            if (--spins == 0u) {
                return Status::IoError;
            }
        }
        const uint8_t in = *reinterpret_cast<volatile uint8_t*>(&spi->DR);
        if (i < rx.size()) {
            rx[i] = in;
        }
    }
    uint32_t spins = kSpiSpinLimit;
    while ((spi->SR & SPI_SR_BSY) != 0u) {
        if (--spins == 0u) {
            return Status::IoError;
        }
    }
    return Status::Ok;
#endif
}

} // namespace cogitor::hal::stm32
