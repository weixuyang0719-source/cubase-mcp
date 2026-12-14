#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace p0_insert_move_profile {
constexpr uintptr_t writer = 0x1d5f430;
constexpr uintptr_t empty_worker = 0x1d5f9c0;
constexpr uintptr_t slot_category = 0x1d49ef0;
constexpr uintptr_t slot_ordinal_offset = 0x280;
constexpr uintptr_t slot_folder_getter = 0x455e600;
constexpr uintptr_t slot_device_getter = 0x1d4ee00;
constexpr uintptr_t slot_forbidden_getter = 0x1d4f0d0;
constexpr uintptr_t folder_size_getter = 0x455e690;
constexpr uintptr_t folder_index_getter = 0x455e6b0;
constexpr uintptr_t slot_vtable = 0x5f77f80;
constexpr uintptr_t mixer_folder_vtables[] = {0x5f7ae68, 0x627e088};
static constexpr uint32_t nt_timestamp = 0x6a1d4730, image_size = 0x824c000;
static constexpr const auto& stock_drop_writer_dispatch = ::compat_pins::tokens.k721;
static constexpr const auto& stock_transfer_writer = ::compat_pins::tokens.k722;
static constexpr const auto& stock_slot_roles_and_occupancy = ::compat_pins::tokens.k723;
static constexpr const auto& stock_same_folder_route = ::compat_pins::tokens.k724;
static constexpr const auto& stock_move_worker_call = ::compat_pins::tokens.k725;
static constexpr const auto& stock_scope_end = ::compat_pins::tokens.k726;
static constexpr const auto& stock_transfer_bracket = ::compat_pins::tokens.k727;
static constexpr const auto& stock_native_empty_worker = ::compat_pins::tokens.k728;
static constexpr const auto& stock_attached_device_move = ::compat_pins::tokens.k729;
static constexpr const auto& stock_move_processing_scope = ::compat_pins::tokens.k730;
static constexpr const auto& stock_move_worker = ::compat_pins::tokens.k731;
static constexpr const auto& stock_direct_transfer_branch = ::compat_pins::tokens.k732;
static constexpr const auto& stock_select_origin_or_gap = ::compat_pins::tokens.k733;
static constexpr const auto& stock_find_other_gap = ::compat_pins::tokens.k734;
static constexpr const auto& stock_forward_shift_step = ::compat_pins::tokens.k735;
static constexpr const auto& stock_reverse_shift_step = ::compat_pins::tokens.k736;
static constexpr const auto& stock_final_attach = ::compat_pins::tokens.k737;
static constexpr const auto& stock_target_category = ::compat_pins::tokens.k738;
static constexpr const auto& stock_insert_category_bitmap_lookup = ::compat_pins::tokens.k739;
static constexpr const auto& stock_insert_category_bitmap = ::compat_pins::tokens.k740;
static constexpr const auto& slot_parent_accessor = ::compat_pins::tokens.k23;
static constexpr const auto& slot_attached_device_accessor = ::compat_pins::tokens.k741;
static constexpr const auto& slot_edit_restriction_accessor = ::compat_pins::tokens.k742;
static constexpr const auto& folder_class_and_kind = ::compat_pins::tokens.k743;
static constexpr const auto& folder_size_accessor = ::compat_pins::tokens.k744;
static constexpr const auto& folder_indexed_slot_accessor = ::compat_pins::tokens.k745;
struct Pin { uintptr_t rva; const unsigned char* data; size_t size; };
static constexpr Pin pins[] = {
    {0x1d610a3, stock_drop_writer_dispatch, sizeof(stock_drop_writer_dispatch)},
    {0x1d5f430, stock_transfer_writer, sizeof(stock_transfer_writer)},
    {0x1d5f555, stock_slot_roles_and_occupancy, sizeof(stock_slot_roles_and_occupancy)},
    {0x1d5f682, stock_same_folder_route, sizeof(stock_same_folder_route)},
    {0x1d5f818, stock_move_worker_call, sizeof(stock_move_worker_call)},
    {0x1d5f8ac, stock_scope_end, sizeof(stock_scope_end)},
    {0x1d62930, stock_transfer_bracket, sizeof(stock_transfer_bracket)},
    {0x1d5f9c0, stock_native_empty_worker, sizeof(stock_native_empty_worker)},
    {0x1d5fa64, stock_attached_device_move, sizeof(stock_attached_device_move)},
    {0x3359df0, stock_move_processing_scope, sizeof(stock_move_processing_scope)},
    {0x1d617a0, stock_move_worker, sizeof(stock_move_worker)},
    {0x1d61859, stock_direct_transfer_branch, sizeof(stock_direct_transfer_branch)},
    {0x1d61ae8, stock_select_origin_or_gap, sizeof(stock_select_origin_or_gap)},
    {0x1d61b92, stock_find_other_gap, sizeof(stock_find_other_gap)},
    {0x1d61d69, stock_forward_shift_step, sizeof(stock_forward_shift_step)},
    {0x1d61e99, stock_reverse_shift_step, sizeof(stock_reverse_shift_step)},
    {0x1d61f65, stock_final_attach, sizeof(stock_final_attach)},
    {0x1d49ef0, stock_target_category, sizeof(stock_target_category)},
    {0x2c04220, stock_insert_category_bitmap_lookup, sizeof(stock_insert_category_bitmap_lookup)},
    {0x75e8798, stock_insert_category_bitmap, sizeof(stock_insert_category_bitmap)},
    {0x455e600, slot_parent_accessor, sizeof(slot_parent_accessor)},
    {0x1d4ee00, slot_attached_device_accessor, sizeof(slot_attached_device_accessor)},
    {0x1d4f0d0, slot_edit_restriction_accessor, sizeof(slot_edit_restriction_accessor)},
    {0x1d63870, folder_class_and_kind, sizeof(folder_class_and_kind)},
    {0x455e690, folder_size_accessor, sizeof(folder_size_accessor)},
    {0x455e6b0, folder_indexed_slot_accessor, sizeof(folder_indexed_slot_accessor)},
};
template<class Read, class T> inline bool fetch(Read& read, uintptr_t at, T& value) {
    return at && read(at, &value, sizeof(value));
}

template<class Read> inline bool binary(uintptr_t image, Read& read) {
    uint16_t dos = 0, machine = 0, magic = 0;
    uint32_t nt = 0, signature = 0, stamp = 0, size = 0;
    if (!image || !fetch(read,image,dos) || dos!=0x5a4d ||
        !fetch(read,image+0x3c,nt) || nt<0x40 || nt>0x1000 ||
        !fetch(read,image+nt,signature) || signature!=0x4550 ||
        !fetch(read,image+nt+4,machine) || machine!=0x8664 ||
        !fetch(read,image+nt+8,stamp) || stamp!=nt_timestamp ||
        !fetch(read,image+nt+0x18,magic) || magic!=0x20b ||
        !fetch(read,image+nt+0x50,size) || size!=image_size) return false;
    for (const auto& p: pins) {
        unsigned char actual[512]{};
        if(p.size>sizeof(actual) || !read(image+p.rva,actual,p.size) ||
            compat_pins::compare(actual,p.data,p.size)) return false;
    }
    return true;
}
template<class Read> inline bool method(Read& read, uintptr_t image, uintptr_t vt, unsigned byteOffset, uintptr_t rva) {
    uintptr_t f=0; return fetch(read,vt+byteOffset,f) && f==image+rva;
}
template<class Read> inline bool slotMethods(Read& read, uintptr_t image, uintptr_t owner) {
    uintptr_t vt=0;
    return fetch(read,owner,vt) && vt==image+slot_vtable &&
           method(read,image,vt,0x38,0x1d4f0f0) &&
           method(read,image,vt,0xf0,slot_folder_getter) &&
           method(read,image,vt,0x3a8,slot_device_getter) &&
           method(read,image,vt,0x3f8,slot_forbidden_getter);
}
template<class Read> inline bool folderMethods(Read& read, uintptr_t image, uintptr_t folder) {
    uintptr_t vt=0;
    return fetch(read,folder,vt) &&
        (vt==image+mixer_folder_vtables[0] || vt==image+mixer_folder_vtables[1]) &&
        method(read,image,vt,0x30,0x1d63870) &&
        method(read,image,vt,0x38,0x1d63890) &&
        method(read,image,vt,0xf8,folder_size_getter) &&
        method(read,image,vt,0x100,folder_index_getter);
}
} // namespace p0_insert_move_profile
