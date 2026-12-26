idf_component_register(SRCS "hcd_sim.c" "eth_up.c" INCLUDE_DIRS include
  PRIV_INCLUDE_DIRS ${IDF_PATH}/components/usb/private_include
  REQUIRES usb esp_eth esp_netif esp_event esp_timer WHOLE_ARCHIVE)
foreach(f install uninstall port_init port_deinit port_command port_get_state port_get_speed
  port_handle_event port_recover port_get_context pipe_alloc pipe_get_mps pipe_free pipe_update_mps
  pipe_update_dev_addr pipe_get_context pipe_get_state pipe_get_num_urbs pipe_command pipe_get_event
  urb_enqueue urb_dequeue urb_abort)
  target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=hcd_${f}")
endforeach()
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-misleading-indentation -Wno-implicit-fallthrough -Wno-parentheses)
