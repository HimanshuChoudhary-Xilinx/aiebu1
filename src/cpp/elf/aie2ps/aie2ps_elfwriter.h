// SPDX-License-Identifier: MIT
// Copyright (C) 2024-2026, Advanced Micro Devices, Inc. All rights reserved.

#ifndef _AIEBU_ELF_AIE2PS_ELF_WRITER_H_
#define _AIEBU_ELF_AIE2PS_ELF_WRITER_H_

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <vector>

#include <elfwriter.h>
#include <aie_elf_constants.h>
#include <logger.h>

namespace aiebu {

class aie2ps_elf_writer: public elf_writer
{
public:
  aie2ps_elf_writer(): elf_writer(osabi_aie2ps_group, elf_version_legacy)
  { }
};

class aie2ps_config_elf_writer: public elf_writer
{
  const std::string const_configuration = "configuration";
  const std::string xrt_configuration = ".note.xrt.configuration";
  const std::string const_kernel_signature = "kernel.signature";

public:
  aie2ps_config_elf_writer(): elf_writer(osabi_aie2ps_group, elf_version_legacy_config)
  { }

private:
  // .dump sections are per-instance debug info, named ".dump".
  static bool is_dump_section(const std::shared_ptr<writer>& w)
  {
    auto sw = std::dynamic_pointer_cast<section_writer>(w);
    return sw && sw->get_name().compare(0, 5, ".dump") == 0;
  }

  static uint64_t section_size(const std::shared_ptr<writer>& w)
  {
    auto sw = std::dynamic_pointer_cast<section_writer>(w);
    return sw ? sw->get_data().size() : 0;
  }

public:

  /**
   * This function gets config_writer object which has map<kernel, map<instance, vector<pages>>.
   * It traverse each kernel, its instances and push corresponding pages in elf.
   * It add dynamic section correspondly.
   * It add partition info in note section and finalize to generate elf
   */
  std::vector<char>
  process(std::vector<std::shared_ptr<writer>>& mwriter) override
  {
    auto mconfig_writer = std::dynamic_pointer_cast<config_writer>(mwriter[0]);
    init_symtab();
    uint32_t index=0;

    process_global_custom_sections_if_any(mconfig_writer->get_global_custom_sections());

    // Offsets in this ELF are 32 bit, so control code plus .dump must fit in 4GB.
    // Sum both across every kernel and instance; if the total is too large,
    // leave the .dump sections out and keep the control code.
    uint64_t ctrl_size = 0;
    uint64_t dump_size = 0;
    for (const auto& [kernel, instances] : mconfig_writer->get_kernel_map())
      for (const auto& [iname, sections] : instances)
        for (const auto& w : sections) {
          if (is_dump_section(w))
            dump_size += section_size(w);
          else
            ctrl_size += section_size(w);
        }
    constexpr uint64_t max_elf_size = 0x100000000ULL; // 4GB
    const bool drop_dump = dump_size != 0 && (ctrl_size + dump_size) > max_elf_size;
    if (drop_dump)
      log_warn() << "Cumulative control code size (" << ctrl_size
                 << " bytes) and .dump size (" << dump_size
                 << " bytes) exceeds 4GB; .dump section(s) will not be added to the config ELF\n";

    for( auto& [kernel, instances] : mconfig_writer->get_kernel_map())
    {
       auto kernel_index = add_symtab(kernel);
       for(auto& [iname, instance] : instances)
       {
         auto instance_index = add_symtab_section(iname, kernel_index);
         std::vector<std::shared_ptr<writer>> kept;
         if (drop_dump)
           std::copy_if(instance.begin(), instance.end(), std::back_inserter(kept),
                        [](const std::shared_ptr<writer>& w) { return !is_dump_section(w); });
         const std::vector<std::shared_ptr<writer>>& sections = drop_dump ? kept : instance;
         std::vector<uint32_t> group_data = process_common_helper(sections, get_section_prefix(index));
         // first word is GRP_COMDAT (prepend without O(n) insert-at-begin)
         std::vector<uint32_t> grouped;
         grouped.push_back(1);
         grouped.insert(grouped.end(), group_data.begin(), group_data.end());
         add_group(get_group_name(index), grouped, instance_index);
         index++;
       }
    }
    if (dstr_sec)
      add_dynamic_section();
    std::vector<char> configuration_vec(4);
    auto col = mconfig_writer->get_partition_info()->get_numcolumn();
    std::memcpy(configuration_vec.data(), &col, sizeof(uint32_t));

    add_note(NT_XRT_PARTITION_SIZE, xrt_configuration, configuration_vec);
    auto result = finalize();
    return result;
  }
};
}
#endif //_AIEBU_ELF_AIE2PS_ELF_WRITER_H_
