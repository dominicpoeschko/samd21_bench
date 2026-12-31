cmake_minimum_required(VERSION 3.28)

# Kvasir_SDK: KVASIR_ROOT (variable or environment), else the checkout next to this repository, else fetched; the chip
# package and kvasir_devices the same way (kvasir_locate: Kvasir_SDK cmake/kvasir_locate.cmake)
if(NOT KVASIR_ROOT AND DEFINED ENV{KVASIR_ROOT})
    set(KVASIR_ROOT "$ENV{KVASIR_ROOT}")
endif()
if(NOT KVASIR_ROOT AND EXISTS "${CMAKE_CURRENT_LIST_DIR}/../Kvasir_SDK/cmake/kvasir_locate.cmake")
    get_filename_component(KVASIR_ROOT "${CMAKE_CURRENT_LIST_DIR}/../Kvasir_SDK" ABSOLUTE)
elseif(NOT KVASIR_ROOT)
    include(FetchContent)
    FetchContent_Declare(
        kvasir_sdk
        GIT_REPOSITORY https://github.com/kvasir-io/Kvasir_SDK.git
        GIT_TAG master
        GIT_SHALLOW TRUE
        GIT_SUBMODULES "" SOURCE_SUBDIR fetch-only)
    FetchContent_MakeAvailable(kvasir_sdk)
    set(KVASIR_ROOT "${kvasir_sdk_SOURCE_DIR}")
endif()
include("${KVASIR_ROOT}/cmake/kvasir_locate.cmake")
kvasir_locate(USE_ENVIRONMENT SDK_SUBMODULES ALL CHIP chip_atsamd21 DEVICES)

# The part, before kvasir.cmake includes the chip package: chip_atsamd21 defaults to the ATSAMD21G17L, which has no USB.
set(KVASIR_ATSAMD21_MPU ATSAMD21G18A)

include(${KVASIR_ROOT}/cmake/kvasir.cmake)

project(
    "samd21_bench"
    VERSION 0.1.0
    DESCRIPTION "Bench firmware for the ATSAMD21G18A: bring-up of the chip variant and of the SAM USB backend")

include(${KVASIR_ROOT}/cmake/util.cmake)

# blinky: the variant itself - linker script, clock tree, a pin. No USB, so it says whether a fault is the chip
# package's or the USB backend's.
kvasir_executable_variants(
    blinky
    SOURCES
    src/blinky_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size) # no kvasir_devices: the lean chip/chip.hpp needs none (README "blinky")

# usb_tty: a CDC-ACM echo, kvasir_devices' USB device on the SAM backend.
kvasir_executable_variants(
    usb_tty
    SOURCES
    src/usb_tty_main.cpp
    MIN_STACK_SIZE
    8k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# nvm: the SAM NVM driver's page writes on the last flash row, round after round, read back (NVMCTRL.CTRLB.MANW).
kvasir_executable_variants(
    nvm
    SOURCES
    src/nvm_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# crc: the DMAC's CRC engine as the image's (Kvasir::DmaCrc::Dmac) against Kvasir::Crc::Engine: values, cycles.
kvasir_executable_variants(
    crc
    SOURCES
    src/crc_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# image: the flash self-check - the DSU's CRC32 and the CPU against the descriptor the build wrote (IMAGE_CRC).
kvasir_executable_variants(
    image
    SOURCES
    src/image_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    IMAGE_CRC
    LIBRARIES
    kvasir::devices)

# cancel: the SERCOM I2C master with tickets and deadlines - cancel before the start, at the next byte, a deadline.
kvasir_executable_variants(
    cancel
    SOURCES
    src/cancel_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# hal: the SDK's HAL vocabulary on the SAM - a SERCOM USART that claims its core clock and a DMA channel, clock settings
# that provide them, the UART used only through Hal::Uart::ByteSink / ByteSource (a TX -> RX jumper loops it back).
kvasir_executable_variants(
    hal
    SOURCES
    src/hal_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# usart: the SERCOM USART's receive interrupt; an entry with nothing to do is counted (spuriousInterrupts()), no panic
kvasir_executable_variants(
    usart
    SOURCES
    src/usart_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# write_only: the write-only guard's two classes - a TC3 reset strobe, an EVSYS register with no readable field written
# with one store.
kvasir_executable_variants(write_only SOURCES src/write_only_main.cpp OPTIMIZATION size)

# gates: the clock gates of the block-gate table - PM::isEnabled / disable / enable, the USB's two gates, the check.
kvasir_executable_variants(gates SOURCES src/gates_main.cpp OPTIMIZATION size)

# eic: two EXTINT lines as Startup sub-interrupts, edges made by the pins' own pulls; then a panic on request.
kvasir_executable_variants(
    eic
    SOURCES
    src/eic_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# quadrature: SamQuadratureEncoder, both lines of a knob on EXTINT lines, played by the pins' own pulls - clean,
# bouncing, half turns, a lost edge.
kvasir_executable_variants(
    quadrature
    SOURCES
    src/quadrature_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# clean_start: the image jumps into its own reset vector with SysTick running, PendSV pending, CONTROL.SPSEL, an IRQ
# pending and GCLK0 on the DFLL; the start after each jump checks that Startup put everything back.
kvasir_executable_variants(clean_start SOURCES src/clean_start_main.cpp OPTIMIZATION size)

# nvm_errors: the NVM driver's error results on the last rows - bad key, invalid command, busy, an erase and a write in
# a region locked with LR, a page written without its erase; then a store that retries by itself once UR lifts the lock.
kvasir_executable_variants(
    nvm_errors
    SOURCES
    src/nvm_errors_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size)

# identity: Kvasir::Chip::part / partName and the KVASIR_CHIP_* defines against DSU.DID (DIE, DEVSEL)
kvasir_executable_variants(identity SOURCES src/identity_main.cpp OPTIMIZATION size)

# calibration: Kvasir::Nvm::calibration() (the NVM software calibration area, Table 10-8) against DFLL::factoryTrim, the
# USB pad calibration (hence kvasir::devices) and the old BitField path.
kvasir_executable_variants(
    calibration
    SOURCES
    src/calibration_main.cpp
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# dfll_closed_loop: DFLL::enableClosedLoop on a board without a crystal - the DFLL48M locked to OSC8M / 32 on GCLK1, the
# lock bits and the reference counted by TC3 over 1 s of the 48 MHz SysTick.
kvasir_executable_variants(
    dfll_closed_loop
    SOURCES
    src/dfll_closed_loop_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# clock_tree_open_loop / clock_tree_usb_recovery: Kvasir::Clocks::Sam::Tree's DFLL48M kinds, one source, the kind per
# image; GCLK0, RWS and the DFLL bits read back, a tick every 10 s of SysTick against the printer's clock.
kvasir_executable_variants(
    clock_tree_open_loop
    SOURCES
    src/clock_tree_main.cpp
    OPTIMIZATION
    size
    OUT_TARGETS
    _clock_tree_open_loop)
kvasir_executable_variants(
    clock_tree_usb_recovery
    SOURCES
    src/clock_tree_main.cpp
    OPTIMIZATION
    size
    OUT_TARGETS
    _clock_tree_usb_recovery)
foreach(_t IN LISTS _clock_tree_open_loop)
    target_compile_definitions(${_t} PRIVATE SAMD21_BENCH_TREE_KIND=dfllOpenLoop)
endforeach()
foreach(_t IN LISTS _clock_tree_usb_recovery)
    target_compile_definitions(${_t} PRIVATE SAMD21_BENCH_TREE_KIND=dfllUsbRecovery)
endforeach()

# clock_fallback: the Tree's kind xoscFdpllElseDfll on this board without a crystal - the bounded crystal and FDPLL
# waits give up and the DFLL48M takes over; onCrystal() and the registers read back, a tick every 10 s of SysTick.
kvasir_executable_variants(clock_fallback SOURCES src/clock_fallback_main.cpp OPTIMIZATION size)

# dma_handoff: Kvasir::Hal::handToHardware() / takeFromHardware() / loadHardwareField() around a DMAC RAM-to-RAM block
# on software triggers (no wiring): the descriptor and buffers plain memory, compared after TCMPL.
kvasir_executable_variants(dma_handoff SOURCES src/dma_handoff_main.cpp OPTIMIZATION size)

# wdt: Kvasir::Watchdog ungated and gated under Health::Supervisor, Chip::reboot(), Chip::debuggerPresent() - a tour of
# resets, each checked by the next boot's reset cause.
kvasir_executable_variants(
    wdt
    SOURCES
    src/wdt_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size)

# pins: the SAM pin actions on the generated PORT registers and pin ownership in the Startup list (no wiring);
# -DSAMD21_BENCH_PIN_FAIL=1 and =2 on its compile command must fail (two entries configure one pin; one pin's level
# twice in one list), README "pins".
kvasir_executable_variants(
    pins
    SOURCES
    src/pins_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size)

# register_forms: Register::fromReset (the EIC lines' CONFIGn/EVCTRL: one store, unnamed bits at reset, against a plain
# RMW) and Kvasir::Memory::loadPlain (the serial number's words); -DSAMD21_BENCH_FROM_RESET_FAIL=1 must fail.
kvasir_executable_variants(
    register_forms
    SOURCES
    src/register_forms_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size)

# tone: Kvasir::Tcc::Tone (TccTone.hpp) on TCC0 WO[7] = PA21, measured by the image itself on the pin's input buffer (no
# wiring). Links kvasir::devices for mp-units.
kvasir_executable_variants(
    tone
    SOURCES
    src/tone_main.cpp
    MIN_STACK_SIZE
    4k
    OPTIMIZATION
    size
    LIBRARIES
    kvasir::devices)

# Every main above, taken from the images this file made (no list to forget one in): its umbrella target (`cmake --build
# build --target usb_tty`) and the per-variant umbrellas all_<variant> that `just build-all` builds.
string(JOIN "|" _variant_alternatives ${KVASIR_VARIANTS})
foreach(variant IN LISTS KVASIR_VARIANTS)
    add_custom_target(all_${variant})
endforeach()
get_property(
    _images
    DIRECTORY
    PROPERTY BUILDSYSTEM_TARGETS)
foreach(_image IN LISTS _images)
    get_target_property(_type ${_image} TYPE)
    if(NOT _type STREQUAL "EXECUTABLE" OR NOT _image MATCHES "^(.+)_(${_variant_alternatives})$")
        continue()
    endif()
    set(main ${CMAKE_MATCH_1})
    set(variant ${CMAKE_MATCH_2})
    if(NOT TARGET ${main})
        add_custom_target(${main})
    endif()
    target_include_directories(${_image} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src)
    add_dependencies(${main} ${_image})
    add_dependencies(all_${variant} ${_image})
endforeach()
