#pragma once
#include "asset_capacity.hpp"
#include <cstring>

namespace model_mesh_storage {
inline constexpr uint32_t model_stride=392, original_models=11264;
// Some BO3 draw keys have a 14-bit model field. Preserve that native format.
inline constexpr uint32_t model_slots=16384;
inline constexpr uint32_t model_base_rva=0x5dcb900;
inline constexpr uint32_t metric_a_rva=0x10698100,metric_b_rva=0x106a3100;

// Original headers never move. Extra headers have a single stable dense-index
// segment; every indexed consumer must use the coordinated conversion manifest.
// Model metrics are copied only during activation with native users quiescent.
class Models {
    std::unique_ptr<unsigned char[]> extra_;
    std::unique_ptr<uint32_t[]> metrics_;
    uintptr_t original_{};
    uint32_t capacity_=original_models;
    bool activated_{};
public:
    bool prepare(uintptr_t original) noexcept {
        if(original_ || !original || original%8)return false;
        std::unique_ptr<unsigned char[]> extra(new(std::nothrow)
            unsigned char[(model_slots-original_models)*model_stride]{});
        std::unique_ptr<uint32_t[]> metrics(new(std::nothrow) uint32_t[model_slots*2]);
        if(!extra || !metrics)return false;
        std::memset(metrics.get(),0x7f,model_slots*2*sizeof(uint32_t));
        original_=original;extra_=std::move(extra);metrics_=std::move(metrics);return true;
    }
    bool activate(const asset_capacity::Pool& pool,const void* metric_a,const void* metric_b) noexcept {
        if(activated_ || !original_ || !metric_a || !metric_b ||
            reinterpret_cast<uintptr_t>(pool.original)!=original_ || pool.item_size!=model_stride ||
            pool.capacity!=original_models || pool.singleton || pool.allocated<0 ||
            pool.allocated>pool.capacity)return false;
        std::memcpy(metrics_.get(),metric_a,original_models*sizeof(uint32_t));
        std::memcpy(metrics_.get()+model_slots,metric_b,original_models*sizeof(uint32_t));
        activated_=true;return true;
    }
    bool grow(asset_capacity::Pool& pool) noexcept {
        if(!activated_ || capacity_!=original_models ||
            reinterpret_cast<uintptr_t>(pool.original)!=original_ || pool.item_size!=model_stride ||
            pool.capacity!=original_models || pool.singleton || pool.free_head || pool.allocated!=pool.capacity)
            return false;
        for(size_t n=0;n<model_slots-original_models;++n) {
            auto* pointer=extra_.get()+n*model_stride;
            const auto next=n+1<model_slots-original_models?pointer+model_stride:nullptr;
            std::memcpy(pointer,&next,sizeof(next));
        }
        // Allocation/free already run under the native database synchronization.
        capacity_=model_slots;pool.capacity=model_slots;pool.free_head=extra_.get();return true;
    }
    // Diagnostic only: publish the extra segment ahead of the remaining native
    // free list, so ordinary loads use extended indices. Same synchronization
    // rules as grow().
    bool grow_front(asset_capacity::Pool& pool) noexcept {
        if(!activated_ || capacity_!=original_models ||
            reinterpret_cast<uintptr_t>(pool.original)!=original_ || pool.item_size!=model_stride ||
            pool.capacity!=original_models || pool.singleton)return false;
        for(size_t n=0;n<model_slots-original_models;++n) {
            auto* pointer=extra_.get()+n*model_stride;
            const auto next=n+1<model_slots-original_models?pointer+model_stride:static_cast<unsigned char*>(pool.free_head);
            std::memcpy(pointer,&next,sizeof(next));
        }
        capacity_=model_slots;pool.capacity=model_slots;pool.free_head=extra_.get();return true;
    }
    bool can_restore(const asset_capacity::Pool& pool) const noexcept {
        return capacity_==original_models && reinterpret_cast<uintptr_t>(pool.original)==original_ &&
            pool.item_size==model_stride && pool.capacity==original_models && !pool.singleton;
    }
    void restore_metrics(void* metric_a,void* metric_b) noexcept {
        if(activated_) {
            std::memcpy(metric_a,metrics_.get(),original_models*4);
            std::memcpy(metric_b,metrics_.get()+model_slots,original_models*4);
        }
        activated_=false;
    }
    uintptr_t original() const noexcept{return original_;}
    uintptr_t extra() const noexcept{return reinterpret_cast<uintptr_t>(extra_.get());}
    uint32_t capacity() const noexcept{return capacity_;}
    const uint32_t* capacity_address() const noexcept{return &capacity_;}
    uintptr_t metric(unsigned column) const noexcept {
        return column<2?reinterpret_cast<uintptr_t>(metrics_.get()+column*model_slots):0;
    }
    uintptr_t address(uint32_t index) const noexcept {
        if(!original_ || index>=capacity_)return 0;
        return index<original_models?original_+index*model_stride:
            extra()+static_cast<size_t>(index-original_models)*model_stride;
    }
    uint32_t index(uintptr_t pointer) const noexcept {
        if(!original_)return UINT32_MAX;
        if(pointer>=original_ && pointer-original_<original_models*model_stride &&
            (pointer-original_)%model_stride==0)return static_cast<uint32_t>((pointer-original_)/model_stride);
        if(extra_ && pointer>=extra() && pointer-extra()<(capacity_-original_models)*model_stride &&
            (pointer-extra())%model_stride==0)return original_models+static_cast<uint32_t>((pointer-extra())/model_stride);
        return UINT32_MAX;
    }
};
}
