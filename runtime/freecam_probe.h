// Freecam reverse-engineering probe (freecam_probe.c, XCX_FREECAM_PROBE=1, temporary).
#pragma once
#include "cpu.h"
#include "vk_exec.h"

extern int fc_probe_on;
void fc_probe_init(void);                  // boot.c, once
void fc_probe_draw(const VkExec *ex);      // vk_exec_draw.c, each draw while fc_probe_on
void fc_probe_camera(Cpu *c);              // freecam.c rt_freecam_camera, while fc_probe_on: logs and pokes
void fc_probe_lookat(Cpu *c);              // freecam.c rt_freecam_lookat, while fc_probe_on: look-at phases
