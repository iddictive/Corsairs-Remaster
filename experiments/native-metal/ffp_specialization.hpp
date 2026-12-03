#pragma once
#import <Metal/Metal.h>
#import <dispatch/dispatch.h>
#include <array>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace storm_metal {
// Only dispatch state is constant. Texture presence, alpha coverage, fog,
// colours, transforms and lighting continue to consume the final Uniform.
inline constexpr const char* ffpSpecializationMSL=R"MSL(
constant uint ffpStageCount [[function_constant(0)]];
constant uint4 ffp0_color [[function_constant(4)]];
constant uint4 ffp0_alpha [[function_constant(5)]];
constant uint ffp0_coord [[function_constant(6)]];
constant uint ffp0_result [[function_constant(8)]];
constant uint ffp0_transformFlags [[function_constant(9)]];
constant uint4 ffp1_color [[function_constant(11)]];
constant uint4 ffp1_alpha [[function_constant(12)]];
constant uint ffp1_coord [[function_constant(13)]];
constant uint ffp1_result [[function_constant(15)]];
constant uint ffp1_transformFlags [[function_constant(16)]];
constant uint4 ffp2_color [[function_constant(18)]];
constant uint4 ffp2_alpha [[function_constant(19)]];
constant uint ffp2_coord [[function_constant(20)]];
constant uint ffp2_result [[function_constant(22)]];
constant uint ffp2_transformFlags [[function_constant(23)]];
constant uint4 ffp3_color [[function_constant(25)]];
constant uint4 ffp3_alpha [[function_constant(26)]];
constant uint ffp3_coord [[function_constant(27)]];
constant uint ffp3_result [[function_constant(29)]];
constant uint ffp3_transformFlags [[function_constant(30)]];
Stage ffpStaticStage(uint i,Stage st){
 if(i==0){
  if(is_function_constant_defined(ffp0_color))st.color=ffp0_color;
  if(is_function_constant_defined(ffp0_alpha))st.alpha=ffp0_alpha;
  if(is_function_constant_defined(ffp0_coord))st.coord=ffp0_coord;
  if(is_function_constant_defined(ffp0_result))st.result=ffp0_result;
  if(is_function_constant_defined(ffp0_transformFlags))st.transformFlags=ffp0_transformFlags;
 }else if(i==1){
  if(is_function_constant_defined(ffp1_color))st.color=ffp1_color;
  if(is_function_constant_defined(ffp1_alpha))st.alpha=ffp1_alpha;
  if(is_function_constant_defined(ffp1_coord))st.coord=ffp1_coord;
  if(is_function_constant_defined(ffp1_result))st.result=ffp1_result;
  if(is_function_constant_defined(ffp1_transformFlags))st.transformFlags=ffp1_transformFlags;
 }else if(i==2){
  if(is_function_constant_defined(ffp2_color))st.color=ffp2_color;
  if(is_function_constant_defined(ffp2_alpha))st.alpha=ffp2_alpha;
  if(is_function_constant_defined(ffp2_coord))st.coord=ffp2_coord;
  if(is_function_constant_defined(ffp2_result))st.result=ffp2_result;
  if(is_function_constant_defined(ffp2_transformFlags))st.transformFlags=ffp2_transformFlags;
 }else if(i==3){
  if(is_function_constant_defined(ffp3_color))st.color=ffp3_color;
  if(is_function_constant_defined(ffp3_alpha))st.alpha=ffp3_alpha;
  if(is_function_constant_defined(ffp3_coord))st.coord=ffp3_coord;
  if(is_function_constant_defined(ffp3_result))st.result=ffp3_result;
  if(is_function_constant_defined(ffp3_transformFlags))st.transformFlags=ffp3_transformFlags;
 }
 return st;
}
)MSL";

class FfpSpecialization {
public:
 static constexpr uint32_t kMaxSpecializedStages=4;
 static constexpr size_t kMaxVariants=256;
 using Material=std::array<uint32_t,1+kMaxSpecializedStages*11>; // count + four eleven-word stages
private:
 using Key=std::pair<uint64_t,Material>;
 struct Entry {id<MTLRenderPipelineState> pipeline=nil;bool finished=false;};
 struct State {
  std::mutex mutex;
  std::map<Key,Entry> entries;
  std::atomic<uint32_t> completedSerial{0};
  bool cancelled=false;
 };
 struct RenderSlot {
  enum class Status : uint8_t {Empty=0,Pending,Ready,Failed};
  Key key{};
  id<MTLRenderPipelineState> pipeline=nil;
  uint32_t pendingSerial=0;
  Status status=Status::Empty;
 };
 static uint64_t hashKey(const Key&key)noexcept{
  uint64_t h=key.first^0x9e3779b97f4a7c15ull;
  h^=h>>33;h*=0xff51afd7ed558ccdull;h^=h>>33;
  const uint32_t count=std::min<uint32_t>(key.second[0],kMaxSpecializedStages);
  const size_t words=1+size_t(count)*11;
  for(size_t i=0;i<words;++i){
   h^=key.second[i];
   h*=0x100000001b3ull;
  }
  h^=h>>33;h*=0xc4ceb9fe1a85ec53ull;h^=h>>33;
  return h;
 }
 std::shared_ptr<State> state=std::make_shared<State>();
 dispatch_queue_t compiler=dispatch_queue_create("storm.metal.material-compiler",DISPATCH_QUEUE_SERIAL);
 std::array<RenderSlot,1024> renderCache{};
 size_t renderCacheCount=0;
 bool enabled=[](){const char*mode=std::getenv("STORM_METAL_FFP_SPECIALIZATION");return !mode||std::strcmp(mode,"0")!=0;}();
 uint64_t frames=0,used=0,fallback=0;
public:
 template<class Uniform> static Material material(const Uniform&u){
  Material result{};uint32_t count=0;
  while(count<8&&u.stages[count].color.x!=1)++count;
  result[0]=count;
  if(count>kMaxSpecializedStages)return result;
  for(uint32_t i=0;i<count;++i){const auto&s=u.stages[i];auto*p=result.data()+1+i*11;
   for(unsigned q=0;q<4;++q){p[q]=s.color[q];p[4+q]=s.alpha[q];}
   p[8]=s.coord;p[9]=s.result;p[10]=s.transformFlags;
  }
  return result;
 }
 static MTLFunctionConstantValues*constants(const Material&material){
  auto*values=[MTLFunctionConstantValues new];
  if(material[0]>kMaxSpecializedStages)return values;
  [values setConstantValue:&material[0] type:MTLDataTypeUInt atIndex:0];
  for(unsigned i=0;i<material[0];++i){const auto*p=material.data()+1+i*11;const NSUInteger index=4+i*7;
   [values setConstantValue:p type:MTLDataTypeUInt4 atIndex:index];
   [values setConstantValue:p+4 type:MTLDataTypeUInt4 atIndex:index+1];
   [values setConstantValue:p+8 type:MTLDataTypeUInt atIndex:index+2];
   [values setConstantValue:p+9 type:MTLDataTypeUInt atIndex:index+4];
   [values setConstantValue:p+10 type:MTLDataTypeUInt atIndex:index+5];
  }
  return values;
 }
 bool active()const{return enabled;}
 void drain(){dispatch_sync(compiler,^{});}
 void reset(){
  {std::lock_guard lock(state->mutex);state->cancelled=true;}
  drain();
  for(auto&slot:renderCache)slot={};
  renderCacheCount=0;
  state=std::make_shared<State>();frames=used=fallback=0;
 }
 ~FfpSpecialization(){{std::lock_guard lock(state->mutex);state->cancelled=true;}drain();}
 id<MTLRenderPipelineState> pipeline(id<MTLDevice>device,id<MTLLibrary>library,
     MTLRenderPipelineDescriptor*base,uint64_t baseKey,const Material&material){
  if(!enabled||material[0]>kMaxSpecializedStages)return nil;
  const Key key{baseKey,material};const auto owner=state;
  const size_t mask=renderCache.size()-1;
  size_t idx=size_t(hashKey(key))&mask;
  RenderSlot*slot=nullptr;
  for(size_t probe=0;probe<renderCache.size();++probe){
   auto&candidate=renderCache[idx];
   if(candidate.status==RenderSlot::Status::Empty){slot=&candidate;break;}
   if(candidate.key==key){
    if(candidate.status==RenderSlot::Status::Ready){++used;return candidate.pipeline;}
    if(candidate.status==RenderSlot::Status::Failed){++fallback;return nil;}
    const uint32_t serial=owner->completedSerial.load(std::memory_order_acquire);
    if(serial==candidate.pendingSerial){++fallback;return nil;}
    std::lock_guard lock(owner->mutex);
    auto found=owner->entries.find(key);
    if(found!=owner->entries.end()&&found->second.finished){
     if(found->second.pipeline){
      candidate.pipeline=found->second.pipeline;
      candidate.status=RenderSlot::Status::Ready;
      ++used;return candidate.pipeline;
     }
     candidate.status=RenderSlot::Status::Failed;
     ++fallback;return nil;
    }
    candidate.pendingSerial=serial;
    ++fallback;return nil;
   }
   idx=(idx+1)&mask;
  }
  {
   std::lock_guard lock(owner->mutex);
   auto found=owner->entries.find(key);
   if(found!=owner->entries.end()){
    if(found->second.finished){
     if(found->second.pipeline){
      if(slot&&renderCacheCount<768){slot->key=key;slot->pipeline=found->second.pipeline;slot->status=RenderSlot::Status::Ready;++renderCacheCount;}
      ++used;return found->second.pipeline;
     }
     if(slot&&renderCacheCount<768){slot->key=key;slot->status=RenderSlot::Status::Failed;++renderCacheCount;}
     ++fallback;return nil;
    }
    if(slot&&renderCacheCount<768){slot->key=key;slot->pendingSerial=owner->completedSerial.load(std::memory_order_relaxed);slot->status=RenderSlot::Status::Pending;++renderCacheCount;}
    ++fallback;return nil;
   }
   ++fallback;
   // Pending and failed entries count too; a material flood cannot keep
   // allocating PSOs or retry a compiler failure every draw.
   if(owner->entries.size()>=kMaxVariants){
    if(slot&&renderCacheCount<768){slot->key=key;slot->status=RenderSlot::Status::Failed;++renderCacheCount;}
    return nil;
   }
   owner->entries.emplace(key,Entry{});
   if(slot&&renderCacheCount<768){
    slot->key=key;
    slot->pendingSerial=owner->completedSerial.load(std::memory_order_relaxed);
    slot->status=RenderSlot::Status::Pending;
    ++renderCacheCount;
   }
  }
  MTLRenderPipelineDescriptor*descriptor=[base copy];NSString*name=base.fragmentFunction.name;
  dispatch_async(compiler, ^{
   @autoreleasepool {
    {std::lock_guard lock(owner->mutex);if(owner->cancelled)return;}
    auto values=constants(key.second);
    NSError*error=nil;
    descriptor.fragmentFunction=[library newFunctionWithName:name constantValues:values error:&error];
    id<MTLRenderPipelineState> compiled=descriptor.fragmentFunction?
        [device newRenderPipelineStateWithDescriptor:descriptor error:&error]:nil;
    if(!compiled)std::fprintf(stderr,"[StormMetal] material specialization %s: %s; generic retained\n",name.UTF8String,error.localizedDescription.UTF8String);
    // No Device pointer escapes. Reset/destruction retires this state while
    // the queued compile safely owns its Metal inputs and old cache alone.
    std::lock_guard lock(owner->mutex);
    if(!owner->cancelled){
     auto&entry=owner->entries.at(key);
     entry.pipeline=compiled;
     entry.finished=true;
     owner->completedSerial.fetch_add(1,std::memory_order_release);
    }
   }
  });
  return nil;
 }
 void report(bool profiling){
  if(!profiling||++frames<120)return;
  size_t ready=0,total=0;
  {std::lock_guard lock(state->mutex);total=state->entries.size();for(const auto&entry:state->entries)ready+=entry.second.pipeline!=nil;}
  std::fprintf(stderr,"[StormMetal] ffp-specialize enabled=%d frames=%llu used=%llu fallback=%llu ready=%zu variants=%zu\n",int(enabled),(unsigned long long)frames,(unsigned long long)used,(unsigned long long)fallback,ready,total);
  frames=used=fallback=0;
 }
};
}
