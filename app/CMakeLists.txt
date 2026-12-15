cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(generic_data_logger)

target_include_directories(app PRIVATE include)

target_sources(app PRIVATE
  src/activity_led.c
  src/main.c
  src/sample_dispatcher.c
  src/util/format_utils.c
)

if(CONFIG_GDL_POWER_SOURCE)
  target_sources(app PRIVATE
    src/sampler.c
    src/energy_meter.c
    src/sensors/sensor_current_acs758.c
    src/sensors/sensor_voltage_divider.c
    src/sinks/uart_sink.c
  )
endif()

if(CONFIG_GDL_MOTION_SOURCE)
  target_sources(app PRIVATE src/motion_sampler.c src/util/motion_format.c)
endif()
if(NOT CONFIG_GDL_POWER_SOURCE AND NOT CONFIG_GDL_MOTION_SOURCE)
  message(FATAL_ERROR "No measurement source selected")
endif()

if(CONFIG_POWER_LOGGER_FAKE_ADC)
  target_sources(app PRIVATE src/sensors/adc_backend_fake.c)
endif()

if(CONFIG_POWER_LOGGER_REAL_ADC)
  target_sources(app PRIVATE src/sensors/adc_backend_zephyr.c)
endif()

if(CONFIG_POWER_LOGGER_SD_CSV)
  target_sources(app PRIVATE src/sinks/storage_sink_sd_csv.c)
endif()

if(CONFIG_POWER_LOGGER_SD_CSV OR CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
  target_sources(app PRIVATE src/storage_fs.c)
endif()

if(CONFIG_POWER_LOGGER_MQTT)
  target_sources(app PRIVATE src/sinks/mqtt_sink.c)
endif()

if(CONFIG_POWER_LOGGER_WEB_STATUS_SD_ASSETS)
  message(FATAL_ERROR "Legacy SD-hosted dashboard disabled in reliability candidate; embedded read-only dashboard is supported")
endif()
if(CONFIG_POWER_LOGGER_WEB_STATUS)
  target_sources(app PRIVATE src/sinks/web_status.c)
  zephyr_linker_sources(SECTIONS sections-rom.ld)
  zephyr_linker_section(NAME http_resource_desc_gdl_http KVMA RAM_REGION GROUP RODATA_REGION)
endif()

if(CONFIG_POWER_LOGGER_WEB_STATUS_CAPTIVE_DNS)
  target_sources(app PRIVATE src/captive_dns.c)
endif()

if(CONFIG_POWER_LOGGER_WIFI_AP)
  target_sources(app PRIVATE src/wifi_ap.c)
endif()

if(CONFIG_GDL_LOCAL_MAINTENANCE)
  target_sources(app PRIVATE src/maintenance.c)
endif()

if(CONFIG_GDL_PROGRESS_WATCHDOG)
  target_sources(app PRIVATE src/health_monitor.c)
endif()
