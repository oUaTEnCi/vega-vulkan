#include <vulkan/vulkan.h>
#define VMA_IMPLEMENTATION
#include "vk_mem_alloc.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "cg.h"
#include "shaders/marchShaderIR.h"

#include <vector>
#include <type_traits>
#include <cstdlib>
#include <cassert>
#include <iostream>
#include <fstream>

const uint32_t WORKGROUP_SIZE=16;

/* enum class VulkanRequirements {maxUniformBufferRange=16384,
                               maxStorageBufferRange=134217728,
                               maxPushConstantsSize=128,
                               maxMemoryAllocationCount=4096,
                               maxBoundDescriptorSets=4,
                               maxPerStageDescriptorUniformBuffers=12,
                               maxPerStageDescriptorStorageBuffers=4,
                               maxComputeSharedMemorySize=16384,
                               maxComputeWorkGroupCountX=65535,
                               maxComputeWorkGroupCountY=65535,
                               maxComputeWorkGroupCountZ=65535,
                               maxComputeWorkGroupInvocations=128,
                               maxComputeWorkGroupSizeX=128,
                               maxComputeWorkGroupSizeY=128,
                               maxComputeWorkGroupSizeZ=64,
                               minUniformBufferOffsetAlignment=256,
                               minStorageBufferOffsetAlignment=256,
                               maxMemoryAllocationSize=1073741824,
                               maxBufferSize=1073741824,
                               maxInlineUniformBlockSize=256,
                               maxPerStageDescriptorInlineUniformBlocks=4,
                               maxDescriptorSetInlineUniformBlocks=4,
                               maxInlineUniformTotalSize=256}; */

using namespace std;

template<typename SizeT>
constexpr SizeT AlignDownSize(SizeT Offset, SizeT Alignment) {
  return Offset-Offset%Alignment;
}
template<typename SizeT>
constexpr SizeT AlignUpSize(SizeT Offset, SizeT Alignment) {
  return (Offset+Alignment-1)-(Offset+Alignment-1)%Alignment;
}

struct CameraFrame {
  alignas(16) Vector3 viewpoint, U, V, W;
  float FOVScale;

  CameraFrame() = default;
  CameraFrame(const Vector3 viewpoint_, const Vector3 viewDirection,
              const float VFOV)
      : viewpoint(viewpoint_), FOVScale(tan(degs2rads(VFOV/2.0))) {
    if ((viewDirection-Vector3{0.0, 0.0, 1.0}).length()<1e-3 ||
        (viewDirection-Vector3{0.0, 0.0, -1.0}).length()<1e-3)
      produceOrthonormal(-viewDirection, U, V, W);
    else
      produceOrthonormal(-viewDirection, Vector3{0.0, 0.0, 1.0}, U, V, W);
  }
};

CameraFrame ReadCameraConfig() {
  std::ifstream cameraConfigFS(CAMERACONFIG_FILENAME);
  if (!cameraConfigFS.is_open()) {
    cerr<<"Error: can't open camera config file.\n";
    exit(-1);
  }
  
  Vector3 viewpoint, viewDirection;
  float VFOV;

  if (!(cameraConfigFS>>viewpoint.x && cameraConfigFS>>viewpoint.y &&
            cameraConfigFS>>viewpoint.z &&
        cameraConfigFS>>viewDirection.x && cameraConfigFS>>viewDirection.y &&
            cameraConfigFS>>viewDirection.z &&
        cameraConfigFS>>VFOV)) {
    cerr<<"Error has occured during reading camera config.\n";
    exit(-1);
  }

  if (!(VFOV>=30 && VFOV<=120)) {
    cerr<<"Error: vertical FOV must be in [30, 120] range.\n";
    exit(-1);
  }
  
  viewDirection.normalize();
  return CameraFrame(viewpoint, viewDirection, VFOV);
}

struct Material {
  alignas(16) Vector3 diffuseCoef;
  float PhongExp;
  alignas(16) Vector3 specularCoef;
};

struct PointLight {
  alignas(16) Vector3 position;
  float intens;
};

struct Sphere {
  alignas(16) Vector3 center;
  float radius;
  Material shadeInfo;
};

struct Mandelbulb {
  alignas(16) Vector3 center;
  float power;
  Material shadeInfo;
};

struct VisibleBox {
  alignas(16) float M[4][4];
  Material shadeInfo;

  VisibleBox(const Vector3 origin,
             const float precession, const float nutation,
             const float intrinsic,
             const float AXSize, const float AYSize, const float AZSize,
             const Material &shadeInfo_)
      : shadeInfo(shadeInfo_) {
    float sinAlpha=sin(precession), cosAlpha=cos(precession),
          sinBeta=sin(nutation), cosBeta=cos(nutation),
          sinGamma=sin(intrinsic), cosGamma=cos(intrinsic);
        
    M[0][0]=cosAlpha*cosGamma-sinAlpha*cosBeta*sinGamma;
    M[0][1]=cosAlpha*sinGamma+sinAlpha*cosBeta*cosGamma;
    M[0][2]=sinAlpha*sinBeta;

    M[1][0]=-sinAlpha*cosGamma-cosAlpha*cosBeta*sinGamma;
    M[1][1]=-sinAlpha*sinGamma+cosAlpha*cosBeta*cosGamma;
    M[1][2]=cosAlpha*sinBeta;

    M[2][0]=sinBeta*sinGamma;
    M[2][1]=-sinBeta*cosGamma;
    M[2][2]=cosBeta;

    M[3][0]=AXSize/2.0;
    M[3][1]=AYSize/2.0;
    M[3][2]=AZSize/2.0;

    const Vector3 &OX=*reinterpret_cast<const Vector3*>(M[0]),
                  &OY=*reinterpret_cast<const Vector3*>(M[1]),
                  &OZ=*reinterpret_cast<const Vector3*>(M[2]),
                  center=origin+M[3][0]*OX+M[3][1]*OY+M[3][2]*OZ;
        
    M[0][3]=dot(OX, -center);
    M[1][3]=dot(OY, -center);
    M[2][3]=dot(OZ, -center);
    M[3][3]=1.0;
  }
};

struct BoundingBox {
  alignas(16) float ur[3], bl[3];
};

template<typename T>
struct SceneObjectInfo {
  static constexpr size_t MaxObjectsInScene=1;
};

template<>
struct SceneObjectInfo<PointLight> {
  static constexpr size_t MaxObjectsInScene=10;
};

template<>
struct SceneObjectInfo<Sphere> {
  static constexpr size_t MaxObjectsInScene=10;
};

template<>
struct SceneObjectInfo<VisibleBox> {
  static constexpr size_t MaxObjectsInScene=10;
};

template<>
struct SceneObjectInfo<Mandelbulb> {
  static constexpr size_t MaxObjectsInScene=10;
};

template<typename ...Ts>
class GenericScene {
public:
  template<typename AskedSizeT>
  size_t getSize() {
    assert(false && "Unreachable");
    return 0;
  }
  
  VkDeviceSize computeGpuBufferSize(const VkDeviceSize filledSize) const {
    return filledSize;
  }
  
  void *copy2Mem(void *dstMemStart, const size_t filledSize) const {
    return reinterpret_cast<void*>(
              reinterpret_cast<uintptr_t>(dstMemStart)+filledSize);
  }
};

template<typename FirstT, typename ...RestTs>
class GenericScene<FirstT, RestTs...> : public GenericScene<RestTs...> {
public:
  void add(const FirstT &toAdd) { mStorage.push_back(toAdd); }
  void add(FirstT &&toAdd) { mStorage.push_back(std::move(toAdd)); }
  template<typename T, typename=enable_if_t<!is_same_v<decay_t<T>, FirstT>>>
  void add(T &&toAdd) { GenericScene<RestTs...>::add(std::forward<T>(toAdd)); }

  template<typename AskedSizeT>
  size_t getSize() const {
    if constexpr (is_same_v<AskedSizeT, FirstT>)
      return mStorage.size();
    else
      return GenericScene<RestTs...>::template getSize<AskedSizeT>();
  }

  VkDeviceSize computeGpuBufferSize(VkDeviceSize filledSize=0) const {
    filledSize=AlignUpSize(filledSize, alignof(FirstT))+
               SceneObjectInfo<FirstT>::MaxObjectsInScene*sizeof(FirstT);
    return GenericScene<RestTs...>::computeGpuBufferSize(filledSize);
  }

  void *copy2Mem(void *dstMemStart, size_t filledSize=0) const {
    const size_t objectsCount=min(mStorage.size(),
                                  SceneObjectInfo<FirstT>::MaxObjectsInScene);
    
    filledSize=AlignUpSize(filledSize, alignof(FirstT));
    memcpy(reinterpret_cast<void*>(
              reinterpret_cast<uintptr_t>(dstMemStart)+filledSize),
           mStorage.data(),
           objectsCount*sizeof(FirstT));
    filledSize+=SceneObjectInfo<FirstT>::MaxObjectsInScene*sizeof(FirstT);
    
    return GenericScene<RestTs...>::copy2Mem(dstMemStart, filledSize);
  }
  
private:
  vector<FirstT> mStorage;
};

using Scene=GenericScene<PointLight, Sphere, VisibleBox, Mandelbulb,
                         BoundingBox>;

Scene CreateWorld() {
  Material redM{{1.0, 0.0, 0.0}, 100, {0.5, 0.5, 0.5}},
           greenM{{0.0, 1.0, 0.0}, 100, {0.05, 0.05, 0.05}},
           orangeM{{240.0/255.0, 168.0/255.0, 59.0/255.0}, 10,
                   {0.05, 0.05, 0.05}},
           grayM{{160.0/255.0, 160.0/255.0, 160.0/255.0}, 1000,
                 {0.5, 0.5, 0.5}},
           blueM{{0.0, 0.0, 1.0}, 10, {0.3, 0.3, 0.3}};

  VisibleBox floor({-2.5, -2.5, -1.0}, 0.0, 0.0, 0.0, 5.0, 5.0, 1.0, grayM),
             box1({0.5, 0.5, 0.0}, -0.1*M_PI, 0.0, 0.0, 1.4, 1.4, 2.0, blueM),
             box2({1.4, 0.5, 2.0}, 0.3*M_PI, 0.0, 0.0, 0.5, 0.5, 0.5, orangeM);

  Sphere sph{{-1.25, -1.25, 1.0}, 1.0, greenM};
  Mandelbulb mbulb{{1.25, -1.25, 1.25}, 8.0, redM};
  PointLight plight1{{-2.1, -2.1, 2.5}, 0.8}, plight2{{1.5, -1.5, 3.0}, 0.8};
  BoundingBox sceneBB{{6.0, 6.0, 5.0}, {-6.0, -6.0, -2.0}};

  Scene resultScene;
  resultScene.add(floor);
  resultScene.add(box1);
  resultScene.add(box2);
  resultScene.add(sph);
  resultScene.add(mbulb);
  resultScene.add(plight1);
  resultScene.add(plight2);
  resultScene.add(sceneBB);
  
  return resultScene;
}

struct {
  VkInstance instance;
  VkPhysicalDevice physDevice;
  VkDevice device;
  VkQueue queue;
  VmaAllocator allocator;
  uint32_t queueFamilyIdx;
} gVulkanContext;

VkShaderModule CreateShaderModuleFromIR(const uint32_t *shaderIR,
                                        const uint32_t IRSize) {
  VkShaderModuleCreateInfo shaderModuleCI={};
  shaderModuleCI.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  shaderModuleCI.codeSize=IRSize;
  shaderModuleCI.pCode=shaderIR;
  
  VkShaderModule result;
  vkCreateShaderModule(gVulkanContext.device, &shaderModuleCI, NULL, &result);
  return result;
}

VkShaderModule CreateShaderModuleFromFile(const char * const shaderFilename) {
  ifstream shaderFS(shaderFilename, ios_base::in | ios_base::binary);
  assert(shaderFS.is_open());

  shaderFS.seekg(0, ios::end);
  uint32_t shaderFileSize=shaderFS.tellg();
  assert(shaderFileSize!=-1);
  shaderFS.seekg(0, ios::beg);

  vector<uint32_t> shaderCode((shaderFileSize+sizeof(uint32_t)-1)/
                              sizeof(uint32_t));
  shaderFS.read(reinterpret_cast<char*>(shaderCode.data()),
                shaderFileSize);

  return CreateShaderModuleFromIR(shaderCode.data(),
                                  shaderCode.size()*sizeof(uint32_t));
}

/// NOTE:
/// This function is responsible for initializing minimal context, that is
/// suitable for using Vulkan to perform compute ops on single GPU and with
/// single thread;
/// So, we have:
/// * 1 Vulkan instance without layers/extensions
/// * 1 logical Device corresponding to 1 physical device
/// * 1 queue for compute
void InitializeVulkan() {
  /// Creating Vulkan instance (with api version 1.0)
  {
  /// Specifying Application Info
  VkApplicationInfo applicationI={};
  applicationI.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO;
  applicationI.pApplicationName="vulkan-compute-raymarcher";
  applicationI.applicationVersion=1;
  applicationI.apiVersion=VK_API_VERSION_1_0;
  
  /// Creating the Instance itself
  const char **layers=NULL;
  VkInstanceCreateInfo instanceCI={};
  instanceCI.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  instanceCI.pApplicationInfo=&applicationI;
  instanceCI.enabledLayerCount=0;
  instanceCI.ppEnabledLayerNames=layers;
  instanceCI.enabledExtensionCount=0;
  instanceCI.ppEnabledExtensionNames=NULL;
  
  if (vkCreateInstance(&instanceCI, NULL, &gVulkanContext.instance)!=VK_SUCCESS)
  {
    cerr<<"Error: can't create Vulkan instance.\n";
    exit(-1);
  }
  }

  /// Searching for suitable physical device and queue family
  {
  uint32_t availablePhysDevicesCount=0;
  vkEnumeratePhysicalDevices(gVulkanContext.instance,
                             &availablePhysDevicesCount, NULL);
  vector<VkPhysicalDevice> availablePhysDevices(availablePhysDevicesCount);
  vkEnumeratePhysicalDevices(gVulkanContext.instance,
                             &availablePhysDevicesCount,
                             availablePhysDevices.data());
  
  for (uint32_t PDI=0; PDI<availablePhysDevicesCount; ++PDI) {
    auto checkPhysDevice4ResultImgFormat=[](const VkPhysicalDevice physDevice)
        -> bool {
      VkFormatProperties fmtProperties;
      vkGetPhysicalDeviceFormatProperties(physDevice,
                                          VK_FORMAT_R8G8B8A8_UNORM,
                                          &fmtProperties);

      return fmtProperties.linearTilingFeatures &
             VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
    };

    if (!checkPhysDevice4ResultImgFormat(availablePhysDevices[PDI]))
      continue;
    
    uint32_t availableQueueFamiliesCount=0;
    vkGetPhysicalDeviceQueueFamilyProperties(availablePhysDevices[PDI],
                                             &availableQueueFamiliesCount,
                                             NULL);
    vector<VkQueueFamilyProperties> availableQueueFamilies(
                                        availableQueueFamiliesCount);
    vkGetPhysicalDeviceQueueFamilyProperties(availablePhysDevices[PDI],
                                             &availableQueueFamiliesCount,
                                             availableQueueFamilies.data());
    
    for (uint32_t QFI=0; QFI<availableQueueFamiliesCount; ++QFI)
      if (availableQueueFamilies[QFI].queueFlags & VK_QUEUE_COMPUTE_BIT) {
        gVulkanContext.physDevice=availablePhysDevices[PDI];
        gVulkanContext.queueFamilyIdx=QFI;
        goto device8queue_found;
      }
  }
  cerr<<"Error: can't find suitable physical device.\n";
  vkDestroyInstance(gVulkanContext.instance, NULL);
  exit(-1);
  
device8queue_found:
  ;
  }

  /// Creating logical device
  {
  constexpr float queuePriority=1.0f;
  /// Specifying one family Queues Create Info
  VkDeviceQueueCreateInfo queueCI={};
  queueCI.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queueCI.queueFamilyIndex=gVulkanContext.queueFamilyIdx;
  queueCI.queueCount=1;
  queueCI.pQueuePriorities=&queuePriority;

  /// Creating Logical Device with desired compute-capable queue
  VkDeviceCreateInfo deviceCI={};
  deviceCI.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  deviceCI.queueCreateInfoCount=1;
  deviceCI.pQueueCreateInfos=&queueCI;
  deviceCI.enabledExtensionCount=0;
  deviceCI.ppEnabledExtensionNames=NULL;
  
  vkCreateDevice(gVulkanContext.physDevice, &deviceCI, NULL,
                 &gVulkanContext.device);
  vkGetDeviceQueue(gVulkanContext.device, gVulkanContext.queueFamilyIdx, 0,
                   &gVulkanContext.queue);

  VmaAllocatorCreateInfo allocatorCI={};
  allocatorCI.flags=VMA_ALLOCATOR_CREATE_EXTERNALLY_SYNCHRONIZED_BIT;
  allocatorCI.physicalDevice=gVulkanContext.physDevice;
  allocatorCI.device=gVulkanContext.device;
  allocatorCI.instance=gVulkanContext.instance;
  if (vmaCreateAllocator(&allocatorCI, &gVulkanContext.allocator)!=VK_SUCCESS) {
    cerr<<"Error: cant't initialize VMA library.\n";
    vkDestroyDevice(gVulkanContext.device, NULL);
    vkDestroyInstance(gVulkanContext.instance, NULL);
    exit(-1);
  }
  }
}

void FinalizeVulkan() {
  vmaDestroyAllocator(gVulkanContext.allocator);
  vkDestroyDevice(gVulkanContext.device, NULL);
  vkDestroyInstance(gVulkanContext.instance, NULL);
}

void ProduceImage(const unsigned imageWidth, const unsigned imageHeight,
                  const CameraFrame &camFrame, const Scene &scene) {
  ///Creating buffers; one for uniform data - camera and scene, one for result
  // image
  struct {
    VkBuffer buf;
    VmaAllocation alloc;
  } uniformsBuffer;
  
  struct {
    VkImage img;
    VkImageView imgView;
    VkImageSubresourceRange subresourceInfo;
    VmaAllocation alloc;
  } resultImage;
  {
  VkBufferCreateInfo bufferCI={};
  bufferCI.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  bufferCI.size=AlignUpSize(scene.computeGpuBufferSize(), alignof(CameraFrame))+
                sizeof(CameraFrame);
  bufferCI.usage=VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
  bufferCI.sharingMode=VK_SHARING_MODE_EXCLUSIVE;

  VmaAllocationCreateInfo allocInfo={};
  allocInfo.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
  allocInfo.usage=VMA_MEMORY_USAGE_AUTO;

  if (vmaCreateBuffer(gVulkanContext.allocator, &bufferCI, &allocInfo,
                      &uniformsBuffer.buf, &uniformsBuffer.alloc, NULL)
      !=VK_SUCCESS) {
    cerr<<"Error: can't allocate device memroy for scene buffer.\n";
    return;
  }
  
  VkImageCreateInfo imageCI={};
  imageCI.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  imageCI.imageType=VK_IMAGE_TYPE_2D;
  imageCI.format=VK_FORMAT_R8G8B8A8_UNORM;
  imageCI.extent=VkExtent3D{imageWidth, imageHeight, 1};
  imageCI.mipLevels=1;
  imageCI.arrayLayers=1;
  imageCI.samples=VK_SAMPLE_COUNT_1_BIT;
  imageCI.tiling=VK_IMAGE_TILING_LINEAR;
  imageCI.usage=VK_IMAGE_USAGE_STORAGE_BIT;
  imageCI.sharingMode=VK_SHARING_MODE_EXCLUSIVE;
  imageCI.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  
  allocInfo.flags=VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;

  if (vmaCreateImage(gVulkanContext.allocator, &imageCI, &allocInfo,
                     &resultImage.img, &resultImage.alloc, NULL)
      !=VK_SUCCESS) {
    cerr<<"Error: can't allocate device memory for result image.\n";
    vmaDestroyBuffer(gVulkanContext.allocator, uniformsBuffer.buf,
                     uniformsBuffer.alloc);
    return;
  }
  
  resultImage.subresourceInfo.aspectMask=VK_IMAGE_ASPECT_COLOR_BIT;
  resultImage.subresourceInfo.baseMipLevel=0;
  resultImage.subresourceInfo.levelCount=1;
  resultImage.subresourceInfo.baseArrayLayer=0;
  resultImage.subresourceInfo.layerCount=1;
  
  VkImageViewCreateInfo imageViewCI={};
  imageViewCI.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  imageViewCI.image=resultImage.img;
  imageViewCI.viewType=VK_IMAGE_VIEW_TYPE_2D;
  imageViewCI.format=VK_FORMAT_R8G8B8A8_UNORM;
  imageViewCI.components=VkComponentMapping{VK_COMPONENT_SWIZZLE_IDENTITY,
                                            VK_COMPONENT_SWIZZLE_IDENTITY,
                                            VK_COMPONENT_SWIZZLE_IDENTITY,
                                            VK_COMPONENT_SWIZZLE_IDENTITY};
  imageViewCI.subresourceRange=resultImage.subresourceInfo;
  vkCreateImageView(gVulkanContext.device, &imageViewCI, NULL,
                    &resultImage.imgView);
  }

  // Creating layouts of descriptor sets
  VkDescriptorSetLayout descSetLayout;
  {
  VkDescriptorSetLayoutBinding descBindings[2]={};
  descBindings[0].binding=0;
  descBindings[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  descBindings[0].descriptorCount=1;
  descBindings[0].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;

  descBindings[1].binding=1;
  descBindings[1].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  descBindings[1].descriptorCount=1;
  descBindings[1].stageFlags=VK_SHADER_STAGE_COMPUTE_BIT;
  
  VkDescriptorSetLayoutCreateInfo descSetLayoutCI={};
  descSetLayoutCI.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  descSetLayoutCI.bindingCount=2;
  descSetLayoutCI.pBindings=descBindings;

  vkCreateDescriptorSetLayout(gVulkanContext.device, &descSetLayoutCI, NULL,
                              &descSetLayout);
  }

  // Creating descriptor pool
  VkDescriptorPool descPool;
  {
  VkDescriptorPoolSize descPoolCapacity[2]={};
  descPoolCapacity[0].type=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  descPoolCapacity[0].descriptorCount=1;
  descPoolCapacity[1].type=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  descPoolCapacity[1].descriptorCount=1;
  
  VkDescriptorPoolCreateInfo descPoolCI={};
  descPoolCI.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
  descPoolCI.maxSets=1;
  descPoolCI.poolSizeCount=sizeof(descPoolCapacity)/sizeof(descPoolCapacity[0]);
  descPoolCI.pPoolSizes=descPoolCapacity;
  vkCreateDescriptorPool(gVulkanContext.device, &descPoolCI, NULL, &descPool);
  }

  // Allocating descriptor sets
  VkDescriptorSet descSet;
  {
  VkDescriptorSetAllocateInfo descSetAI={};
  descSetAI.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
  descSetAI.descriptorPool=descPool;
  descSetAI.descriptorSetCount=1;
  descSetAI.pSetLayouts=&descSetLayout;
  vkAllocateDescriptorSets(gVulkanContext.device, &descSetAI, &descSet);
  }

  // Binding our buffers to descriptor set
  {
  VkDescriptorBufferInfo descBufferI={};
  descBufferI.buffer=uniformsBuffer.buf;
  descBufferI.offset=0;
  descBufferI.range=VK_WHOLE_SIZE;

  VkDescriptorImageInfo descImageI={};
  descImageI.imageView=resultImage.imgView;
  descImageI.imageLayout=VK_IMAGE_LAYOUT_GENERAL;
  
  VkWriteDescriptorSet descSetWrites[2]={};
  descSetWrites[0].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  descSetWrites[0].dstSet=descSet;
  descSetWrites[0].dstBinding=0;
  descSetWrites[0].dstArrayElement=0;
  descSetWrites[0].descriptorCount=1;
  descSetWrites[0].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
  descSetWrites[0].pBufferInfo=&descBufferI;

  descSetWrites[1].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  descSetWrites[1].dstSet=descSet;
  descSetWrites[1].dstBinding=1;
  descSetWrites[1].dstArrayElement=0;
  descSetWrites[1].descriptorCount=1;
  descSetWrites[1].descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  descSetWrites[1].pImageInfo=&descImageI;

  vkUpdateDescriptorSets(gVulkanContext.device,
                         sizeof(descSetWrites)/sizeof(descSetWrites[0]),
                         descSetWrites, 0, NULL);
  }

  // Copying data into uniform buffer
  {
  void *uniformsCpuMemory;
  vmaMapMemory(gVulkanContext.allocator, uniformsBuffer.alloc,
               &uniformsCpuMemory);
  void *sceneMemEnd=scene.copy2Mem(uniformsCpuMemory);
  memcpy(reinterpret_cast<void*>(
            AlignUpSize(reinterpret_cast<uintptr_t>(sceneMemEnd),
                        alignof(CameraFrame))),
         &camFrame,
         sizeof(CameraFrame));

  vmaUnmapMemory(gVulkanContext.allocator, uniformsBuffer.alloc);
  vmaFlushAllocation(gVulkanContext.allocator, uniformsBuffer.alloc, 0,
                     VK_WHOLE_SIZE);
  }

  // Creaing compute pipeline layout
  VkPipelineLayout marchPipelineLayout;
  {
  VkPipelineLayoutCreateInfo pipelineLayoutCI={};
  pipelineLayoutCI.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  pipelineLayoutCI.setLayoutCount=1;
  pipelineLayoutCI.pSetLayouts=&descSetLayout;
  pipelineLayoutCI.pushConstantRangeCount=0;
  vkCreatePipelineLayout(gVulkanContext.device, &pipelineLayoutCI, NULL,
                         &marchPipelineLayout);
  }

  // Creating compute pipeline
  VkPipeline marchPipeline;
  {
  VkShaderModule marchShader=CreateShaderModuleFromIR(
      reinterpret_cast<const uint32_t*>(marchShaderIR),
      marchShaderIRSize);

  enum SpecConstants {PointLightsCount, SpheresCount, VisibleBoxesCount,
                      MandelbulbsCount,
                      SpecConstantsCount=MandelbulbsCount+1};

  const uint32_t specConstantsValues[SpecConstantsCount]={
      static_cast<uint32_t>(scene.getSize<PointLight>()),
      static_cast<uint32_t>(scene.getSize<Sphere>()),
      static_cast<uint32_t>(scene.getSize<VisibleBox>()),
      static_cast<uint32_t>(scene.getSize<Mandelbulb>())};
  
  VkSpecializationMapEntry specConstantsMap[SpecConstantsCount]={};
  for (unsigned constI=0; constI<SpecConstantsCount; ++constI) {
    specConstantsMap[constI].constantID=constI;
    specConstantsMap[constI].offset=constI*sizeof(uint32_t);
    specConstantsMap[constI].size=sizeof(uint32_t);
  }

  VkSpecializationInfo specConstantsInfo={};
  specConstantsInfo.mapEntryCount=SpecConstantsCount;
  specConstantsInfo.pMapEntries=specConstantsMap;
  specConstantsInfo.dataSize=sizeof(specConstantsValues);
  specConstantsInfo.pData=specConstantsValues;  

  VkPipelineShaderStageCreateInfo shaderStageCI={};
  shaderStageCI.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  shaderStageCI.stage=VK_SHADER_STAGE_COMPUTE_BIT;
  shaderStageCI.module=marchShader;
  shaderStageCI.pName="main";
  shaderStageCI.pSpecializationInfo=&specConstantsInfo;

  VkComputePipelineCreateInfo pipelineCI={};
  pipelineCI.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
  pipelineCI.stage=shaderStageCI;
  pipelineCI.layout=marchPipelineLayout;
  
  vkCreateComputePipelines(gVulkanContext.device, VK_NULL_HANDLE, 1,
                           &pipelineCI, NULL, &marchPipeline);

  vkDestroyShaderModule(gVulkanContext.device, marchShader, NULL);
  }

  // Creating command buffers pool and allocating single command buffer from it
  VkCommandPool cmdPool;
  VkCommandBuffer marchCmdBuffer;
  {
  VkCommandPoolCreateInfo cmdPoolCI={};
  cmdPoolCI.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  cmdPoolCI.queueFamilyIndex=gVulkanContext.queueFamilyIdx;
  vkCreateCommandPool(gVulkanContext.device, &cmdPoolCI, NULL, &cmdPool);

  VkCommandBufferAllocateInfo cmdBufferAI={};
  cmdBufferAI.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  cmdBufferAI.commandPool=cmdPool;
  cmdBufferAI.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  cmdBufferAI.commandBufferCount=1;
  vkAllocateCommandBuffers(gVulkanContext.device, &cmdBufferAI,
                           &marchCmdBuffer);
  }

  // Recording command to march command buffer
  {
  VkCommandBufferBeginInfo cmdBufferBI={};
  cmdBufferBI.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  cmdBufferBI.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
  vkBeginCommandBuffer(marchCmdBuffer, &cmdBufferBI);

  vkCmdBindPipeline(marchCmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                    marchPipeline);
  vkCmdBindDescriptorSets(marchCmdBuffer, VK_PIPELINE_BIND_POINT_COMPUTE,
                          marchPipelineLayout, /*firstSet=*/0,
                          /*descriptorSetCount=*/1, &descSet,
                          /*dynamicOffsetsCount=*/0, /*pDynamicOffsets*/NULL);

  // Image layout transition from initial to general (required by store to
  // storage image from shader)
  {
  VkImageMemoryBarrier layoutTransitionBarrier={};
  layoutTransitionBarrier.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  layoutTransitionBarrier.srcAccessMask=0;
  layoutTransitionBarrier.dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
  layoutTransitionBarrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED;
  layoutTransitionBarrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
  layoutTransitionBarrier.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  layoutTransitionBarrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
  layoutTransitionBarrier.image=resultImage.img;
  layoutTransitionBarrier.subresourceRange=resultImage.subresourceInfo;
  
  vkCmdPipelineBarrier(marchCmdBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                                       VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0,
                       0, NULL,
                       0, NULL,
                       1, &layoutTransitionBarrier);
  }
  
  vkCmdDispatch(marchCmdBuffer, (imageWidth+WORKGROUP_SIZE-1)/WORKGROUP_SIZE,
                                (imageHeight+WORKGROUP_SIZE-1)/WORKGROUP_SIZE,
                                1);
  vkEndCommandBuffer(marchCmdBuffer);
  }

  // Submitting command buffer to execution
  {
  VkFenceCreateInfo fenceCI={};
  fenceCI.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  VkFence fence;
  vkCreateFence(gVulkanContext.device, &fenceCI, NULL, &fence);
  
  VkSubmitInfo submitInfo={};
  submitInfo.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submitInfo.commandBufferCount=1;
  submitInfo.pCommandBuffers=&marchCmdBuffer;
  vkQueueSubmit(gVulkanContext.queue, 1, &submitInfo, fence);

  vkWaitForFences(gVulkanContext.device, 1, &fence, VK_TRUE, ~(uint64_t)0);

  vkDestroyFence(gVulkanContext.device, fence, NULL);
  }

  // Reading result image
  {
  vector<uint8_t> resultImageCpuMem(imageWidth*imageHeight*4);
  vmaCopyAllocationToMemory(gVulkanContext.allocator, resultImage.alloc, 0,
                            resultImageCpuMem.data(),
                            imageWidth*imageHeight*4);
  
  stbi_flip_vertically_on_write(1);
  if (stbi_write_png("marcher_result.png", imageWidth, imageHeight, 4,
                     resultImageCpuMem.data(), 4*imageWidth)
      ==0)
    cerr<<"Error: can't write result image to .png file.\n";
  }
  
  vkDestroyCommandPool(gVulkanContext.device, cmdPool, NULL);
  vkDestroyPipeline(gVulkanContext.device, marchPipeline, NULL);
  vkDestroyPipelineLayout(gVulkanContext.device, marchPipelineLayout, NULL);
  vkDestroyDescriptorPool(gVulkanContext.device, descPool, NULL);
  vkDestroyDescriptorSetLayout(gVulkanContext.device, descSetLayout, NULL);
  vkDestroyImageView(gVulkanContext.device, resultImage.imgView, NULL);
  vmaDestroyImage(gVulkanContext.allocator, resultImage.img, resultImage.alloc);
  vmaDestroyBuffer(gVulkanContext.allocator, uniformsBuffer.buf,
                   uniformsBuffer.alloc);
}


int main() {
  auto worldScene=CreateWorld();
  CameraFrame camFrame=ReadCameraConfig();
  
  InitializeVulkan();
  
  ProduceImage(1920, 1080, camFrame, worldScene);

  FinalizeVulkan();
}
