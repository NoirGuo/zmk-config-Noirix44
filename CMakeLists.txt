if(CONFIG_NOIRIX44_ESB_RETARGET)
  target_sources(app PRIVATE src/esb_retarget.c)
endif()

if(CONFIG_NOIRIX44_DUAL_MODE)
  target_sources(app PRIVATE src/mode_switch.c)
endif()

if(CONFIG_NOIRIX44_ESB_COEXIST)
  target_sources(app PRIVATE src/esb_host.c)
endif()
