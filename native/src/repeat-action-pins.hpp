#pragma once
#include <cstdint>
#include <cstddef>
namespace repeat_action {
struct Pin {uintptr_t rva;const unsigned char (&bytes)[16];};
static const Pin pins[]={
{0x4ccb324,::compat_pins::tokens.k175}, // allocate
{0x46aa870,::compat_pins::tokens.k139}, // construct
{0x46ab060,::compat_pins::tokens.k1159}, // set_int
{0x46ab190,::compat_pins::tokens.k1160}, // get_int
{0x39c19c0,::compat_pins::tokens.k1161}, // release
{0x365df50,::compat_pins::tokens.k1162}, // class_name_getter
{0x46aa8a8,::compat_pins::tokens.k1163}, // constructor_primary_vt_assignment
{0x46aa980,::compat_pins::tokens.k1164}, // constructor_return_this
{0x3658c60,::compat_pins::tokens.k1165}, // action_delete_destructor
{0x47eb607,::compat_pins::tokens.k1166}, // command_processor_holder_address
};
static constexpr uintptr_t imageSize=0x824c000;
static constexpr uintptr_t commandProcessorHolder=0x77c29c0;
static constexpr uintptr_t actionVtable=0x62a6830;
static constexpr uintptr_t actionClassName=0x5ed8310;
}
