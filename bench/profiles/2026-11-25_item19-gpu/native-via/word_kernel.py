# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reuse the native via Vulkan setup for one dispatch over word arrays."""
from pathlib import Path


def adapter():
    s=Path(__file__).with_name("via_gpu.hpp").read_text()
    a=s.index("    void run(")
    b=s.index("        VkBufferCreateInfo",a)
    s=s[:a]+"""    void words(uint32_t a,uint32_t b,uint32_t c,uint32_t d,uint32_t e,
               const std::vector<uint32_t>& input,std::vector<uint32_t>& output) {
        VkDeviceSize bytes=(input.size()+output.size())*4;
        if(bytes>properties.limits.maxStorageBufferRange) throw std::runtime_error("map exceeds GPU buffer limit");
"""+s[b:]
    a=s.index("        ptr[3*words")
    b=s.index("        VkDescriptorBufferInfo",a)
    s=s[:a]+"        std::memcpy(ptr,input.data(),4*input.size());\n"+s[b:]
    return s.replace("(words+63)/64","(output.size()+63)/64").replace(
        "w,h,radius,static_cast<uint32_t>(disk.size()),static_cast<uint32_t>(words),gx","a,b,c,d,e,gx").replace(
        "std::memcpy(sites,ptr+2*words,n);","std::memcpy(output.data(),ptr+input.size(),4*output.size());")


def portable_adapter():
    """Build the shared Vulkan setup used by the persistent-buffer experiments."""
    vk = adapter().replace("class Kernel {", "class Kernel {\nprotected:", 1)
    vk = vk.replace("        check(vkCreateInstance", """#ifdef __APPLE__
        const char* portability = VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME;
        ici.flags = VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
        ici.enabledExtensionCount = 1;
        ici.ppEnabledExtensionNames = &portability;
#endif
        check(vkCreateInstance""").replace("            if(properties.deviceType", """#ifdef __APPLE__
            if(properties.deviceType==VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU) { physical=adapter; break; }
#endif
            if(properties.deviceType""").replace("        check(vkCreateDevice", """#ifdef __APPLE__
        const char* subset = "VK_KHR_portability_subset";
        dci.enabledExtensionCount = 1;
        dci.ppEnabledExtensionNames = &subset;
#endif
        check(vkCreateDevice""")
    return vk
