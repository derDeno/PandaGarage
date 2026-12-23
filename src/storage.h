#pragma once
#include <esp_http_server.h>
#include "upload.h"

bool layoutValid();
bool initStorage();
bool storageMounted();
bool clearLogs();
void startLogs();
bool disableAccessLog();
esp_err_t logRequest(httpd_req_t *req, bool access);
UploadResult installUpload(httpd_req_t *req, void (*progress)(int));
