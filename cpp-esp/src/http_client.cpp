
#include <ESP8266HTTPClient.h>
#include "../include/http_client.hpp"

HttpClient::HttpClient(const std::string& base_url, uint32_t timeout_ms)
    : base_url_(base_url), timeout_ms_(timeout_ms) {}

HttpClient::~HttpClient() {}

void HttpClient::setDefaultHeaders(const char* keys[], const char* values[], int count) {
    default_header_count = (count > 10) ? 10 : count;
    for (int i = 0; i < default_header_count; ++i) {
        default_header_keys[i] = keys[i];
        default_header_values[i] = values[i];
    }
}

HttpResponse HttpClient::post(const char* endpoint, const char* data, size_t len,
                              const char* content_type,
                              const char* header_keys[], const char* header_values[], int header_count) {
    HttpResponse response;
    HTTPClient http;
    char url[256];
    snprintf(url, sizeof(url), "%s%s", base_url_.c_str(), endpoint);
    WiFiClient client;
    http.begin(client, url);
    // Set timeout (seconds) based on configured milliseconds
    uint32_t to_sec = timeout_ms_ ? ((timeout_ms_ + 999) / 1000) : 5;
    http.setTimeout((int)to_sec);
    if (content_type && strlen(content_type) > 0) {
        http.addHeader("Content-Type", content_type);
    } else {
        http.addHeader("Content-Type", "application/json");
    }
    // Add default headers
    for (int i = 0; i < default_header_count; ++i) {
        http.addHeader(default_header_keys[i].c_str(), default_header_values[i].c_str());
        response.header_keys[i] = default_header_keys[i];
        response.header_values[i] = default_header_values[i];
    }
    // Add custom headers
    int total_headers = default_header_count;
    for (int i = 0; i < header_count && total_headers < 10; ++i, ++total_headers) {
        http.addHeader(header_keys[i], header_values[i]);
        response.header_keys[total_headers] = header_keys[i];
        response.header_values[total_headers] = header_values[i];
    }
    response.header_count = total_headers;
    int httpCode = http.POST((uint8_t*)data, len);
    response.status_code = httpCode;
    response.body = http.getString().c_str();
    http.end();
    return response;
}

HttpResponse HttpClient::get(const char* endpoint,
                             const char* header_keys[], const char* header_values[], int header_count) {
    HttpResponse response;
    HTTPClient http;
    char url[256];
    snprintf(url, sizeof(url), "%s%s", base_url_.c_str(), endpoint);
    WiFiClient client;
    http.begin(client, url);
    uint32_t to_sec = timeout_ms_ ? ((timeout_ms_ + 999) / 1000) : 5;
    http.setTimeout((int)to_sec);
    // Add default headers
    for (int i = 0; i < default_header_count; ++i) {
        http.addHeader(default_header_keys[i].c_str(), default_header_values[i].c_str());
        response.header_keys[i] = default_header_keys[i];
        response.header_values[i] = default_header_values[i];
    }
    // Add custom headers
    int total_headers = default_header_count;
    for (int i = 0; i < header_count && total_headers < 10; ++i, ++total_headers) {
        http.addHeader(header_keys[i], header_values[i]);
        response.header_keys[total_headers] = header_keys[i];
        response.header_values[total_headers] = header_values[i];
    }
    response.header_count = total_headers;
    int httpCode = http.GET();
    response.status_code = httpCode;
    response.body = http.getString().c_str();
    http.end();
    return response;
}
