#pragma once

#ifdef TEST_PUSH_DISABLED
#define CONFIG_BABY_HEALTH_CLOUD_PUSH_ENABLED 0
#else
#define CONFIG_BABY_HEALTH_CLOUD_PUSH_ENABLED 1
extern const char *test_cloud_url;
extern const char *test_cloud_username;
extern const char *test_cloud_token;
extern const char *test_cloud_job;
extern const char *test_cloud_instance;
extern const char *test_cloud_ntp_server;
#define CONFIG_BABY_HEALTH_CLOUD_URL test_cloud_url
#define CONFIG_BABY_HEALTH_CLOUD_USERNAME test_cloud_username
#define CONFIG_BABY_HEALTH_CLOUD_TOKEN test_cloud_token
#define CONFIG_BABY_HEALTH_CLOUD_JOB test_cloud_job
#define CONFIG_BABY_HEALTH_CLOUD_INSTANCE test_cloud_instance
#define CONFIG_BABY_HEALTH_CLOUD_NTP_SERVER test_cloud_ntp_server
#define CONFIG_BABY_HEALTH_CLOUD_TIMEOUT_MS 5000
#define CONFIG_BABY_HEALTH_CLOUD_INTERVAL_SECONDS 60
#endif
