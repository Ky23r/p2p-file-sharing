/**
 * @file config.h
 * @brief Declares the persistent client ID loader.
 */

#ifndef P2P_CLIENT_CONFIG_H
#define P2P_CLIENT_CONFIG_H

#include <stdint.h>

/**
 * @brief Loads a saved client ID or publishes a new one if absent.
 * @param path Client ID file.
 * @param[out] id The saved client ID on success.
 * @return 0 on success or -1 with errno set.
 * @note Load the saved ID or create one if the file is absent. Returns -1 with
 * errno on failure. An existing file is never overwritten.
 */
int config_load_client_id(const char *path, uint32_t *id);

#endif
