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
