#pragma once
namespace audio_track_mixer_profile {
template<class Read> bool verified(uintptr_t image,Read read){
 static constexpr const auto& registration = ::compat_pins::tokens.k90;
 unsigned char registration_actual[sizeof(registration)]{};if(!read(image+0x15ced10,registration_actual,sizeof(registration))|| compat_pins::compare(registration_actual,registration,sizeof(registration)))return false;
 static constexpr const auto& state_constructor_store = ::compat_pins::tokens.k91;
 unsigned char state_constructor_store_actual[sizeof(state_constructor_store)]{};if(!read(image+0x1e8af4b,state_constructor_store_actual,sizeof(state_constructor_store))|| compat_pins::compare(state_constructor_store_actual,state_constructor_store,sizeof(state_constructor_store)))return false;
 static constexpr const auto& event_to_Audio_state_role = ::compat_pins::tokens.k92;
 unsigned char event_to_Audio_state_role_actual[sizeof(event_to_Audio_state_role)]{};if(!read(image+0x1e844b0,event_to_Audio_state_role_actual,sizeof(event_to_Audio_state_role))|| compat_pins::compare(event_to_Audio_state_role_actual,event_to_Audio_state_role,sizeof(event_to_Audio_state_role)))return false;
 static constexpr const auto& formal_channel_getter = ::compat_pins::tokens.k93;
 unsigned char formal_channel_getter_actual[sizeof(formal_channel_getter)]{};if(!read(image+0x31e5260,formal_channel_getter_actual,sizeof(formal_channel_getter))|| compat_pins::compare(formal_channel_getter_actual,formal_channel_getter,sizeof(formal_channel_getter)))return false;
 static constexpr const auto& state_class_name = ::compat_pins::tokens.k94;
 unsigned char state_class_name_actual[sizeof(state_class_name)]{};if(!read(image+0x5f8ead0,state_class_name_actual,sizeof(state_class_name))|| compat_pins::compare(state_class_name_actual,state_class_name,sizeof(state_class_name)))return false;
 return true;}
}