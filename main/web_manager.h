#pragma once

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_spiffs.h"
#include "esp_http_server.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "esp_wifi.h"

extern void set_brightness(uint8_t dana);
extern void restore_brightness(void);
#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

static const char *WM_TAG = "WEB_MGR";
static const char *WM_SPIFFS_BASE = "/spiffs";
static const char *WM_SPIFFS_PART = "storage";

// Interfejs WWW (Dark Mode, obsluga wszystkich 6 funkcji)
static const char WM_HTML[] =
    "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>ESP32 Manager</title><style>"
    "body{font-family:sans-serif;max-width:720px;margin:20px auto;padding:0 14px;background:#121212;color:#e0e0e0}"
    ".card{background:#1e1e1e;padding:16px;border-radius:8px;margin-bottom:16px;border:1px solid #333}"
    "h3{margin-top:0;color:#4fc3f7}button{background:#0288d1;color:#fff;border:0;padding:8px 14px;border-radius:4px;cursor:pointer;margin:4px 2px}"
    "button.del{background:#c62828}button.view{background:#2e7d32}button:disabled{background:#555}"
    "progress{width:100%;height:18px;margin-top:8px}table{width:100%;border-collapse:collapse;margin-top:10px}"
    "td,th{border-bottom:1px solid #333;padding:8px;text-align:left}"
    "pre{background:#000;padding:12px;border-radius:4px;overflow-x:auto;max-height:300px;color:#a5d6a7;white-space:pre-wrap}"
    "</style></head><body><h2>ESP32 OTA &amp; SPIFFS Manager</h2>"

    "<div class='card'><h3>1. Update APP (.bin)</h3>"
    "<input type='file' id='f_app' accept='.bin'> <button onclick=\"sendBin('/ota_app','f_app','p_app','s_app')\">Wgraj App</button>"
    "<progress id='p_app' value='0' max='100'></progress><div id='s_app'>Gotowy</div></div>"

    "<div class='card'><h3>2. Update ALL SPIFFS (storage.bin)</h3>"
    "<input type='file' id='f_spf' accept='.bin'> <button onclick=\"sendBin('/ota_spiffs','f_spf','p_spf','s_spf')\">Wgraj caly SPIFFS</button>"
    "<a href='/spiffs_dump' download='spiffs_backup.bin'><button class='view'>Pobierz backup SPIFFS</button></a>"
    "<progress id='p_spf' value='0' max='100'></progress><div id='s_spf'>Gotowy</div></div>"

    "<div class='card'><h3>3. Dodaj / Nadpisz plik w SPIFFS</h3>"
    "<input type='file' id='f_one'> <button onclick='upOne()'>Wyslij plik</button>"
    "<progress id='p_one' value='0' max='100'></progress><div id='s_one'>Gotowy</div></div>"

    "<div class='card'><h3>4. Pliki w SPIFFS <button onclick='loadList()'>Odswiez liste</button> <button class='view' id='bzip' onclick='zipAll()'>Pobierz wszystkie (.zip)</button></h3>"
    "<table><thead><tr><th>Nazwa pliku</th><th>Rozmiar</th><th>Akcje</th></tr></thead><tbody id='flist'></tbody></table>"
    "<h4>Podglad pliku: <span id='vname'>-</span></h4><pre id='vcontent'>Kliknij 'Podglad' przy wybranym pliku...</pre></div>"

    "<script>"
    "function sendBin(url,fid,pid,sid){const f=document.getElementById(fid).files[0];if(!f)return;"
    "const p=document.getElementById(pid),s=document.getElementById(sid),t0=Date.now();s.innerText='Wysylanie...';"
    "const x=new XMLHttpRequest();x.open('POST',url,true);"
    "x.upload.onprogress=e=>{if(e.lengthComputable){const v=Math.round(e.loaded/e.total*100),dt=(Date.now()-t0)/1000,kb=dt>0?Math.round(e.loaded/1024/dt):0;p.value=v;s.innerText=v+'% ('+kb+' KB/s)';}};"
    "x.onload=()=>{const dt=((Date.now()-t0)/1000).toFixed(1),kb=dt>0?Math.round(f.size/1024/dt):0;s.innerText=(x.status==200)?'Sukces w '+dt+'s ('+kb+' KB/s)! '+x.responseText:'Blad: '+x.responseText;if(x.status==200)loadList();};"
    "x.onerror=()=>{s.innerText='Blad polaczenia';};x.send(f);}"

    "function upOne(){const f=document.getElementById('f_one').files[0];if(!f)return;"
    "sendBin('/spiffs_upload?name='+encodeURIComponent(f.name),'f_one','p_one','s_one');}"

    "function loadList(){fetch('/spiffs_list').then(r=>r.json()).then(arr=>{"
    "const tb=document.getElementById('flist');tb.innerHTML='';"
    "arr.forEach(item=>{const n=encodeURIComponent(item.name);"
    "tb.innerHTML+=`<tr><td>${item.name}</td><td>${item.size} B</td><td>"
    "<button class='view' onclick=\"viewFile('${n}')\">Podglad</button>"
    "<a href='/spiffs_file?name=${n}' download='${item.name}'><button>Pobierz</button></a>"
    "<button class='del' onclick=\"delFile('${n}')\">Usun</button></td></tr>`;});});}"

    "function viewFile(n){document.getElementById('vname').innerText=decodeURIComponent(n);"
    "fetch('/spiffs_file?name='+n).then(r=>r.text()).then(t=>{document.getElementById('vcontent').innerText=t;});}"

    "function delFile(n){if(!confirm('Usunac plik?'))return;"
    "fetch('/spiffs_file?name='+n,{method:'DELETE'}).then(()=>loadList());}"
    "function crc32(b){let c=-1;for(let i=0;i<b.length;i++){c^=b[i];for(let k=0;k<8;k++)c=(c>>>1)^(0xEDB88320&-(c&1));}return(c^-1)>>>0;}"
    "async function zipAll(){const btn=document.getElementById('bzip');btn.disabled=true;btn.innerText='Pakowanie...';"
    "try{const list=await(await fetch('/spiffs_list')).json();const enc=new TextEncoder();let parts=[],cd=[],off=0;"
    "for(const it of list){const data=new Uint8Array(await(await fetch('/spiffs_file?name='+encodeURIComponent(it.name))).arrayBuffer());"
    "const nm=enc.encode(it.name),crc=crc32(data),sz=data.length;"
    "const lh=new Uint8Array(30+nm.length),lv=new DataView(lh.buffer);"
    "lv.setUint32(0,0x04034b50,true);lv.setUint16(4,20,true);lv.setUint32(14,crc,true);lv.setUint32(18,sz,true);lv.setUint32(22,sz,true);lv.setUint16(26,nm.length,true);"
    "lh.set(nm,30);parts.push(lh,data);"
    "const ch=new Uint8Array(46+nm.length),cv=new DataView(ch.buffer);"
    "cv.setUint32(0,0x02014b50,true);cv.setUint16(4,20,true);cv.setUint16(6,20,true);cv.setUint32(16,crc,true);cv.setUint32(20,sz,true);cv.setUint32(24,sz,true);cv.setUint16(28,nm.length,true);cv.setUint32(42,off,true);"
    "ch.set(nm,46);cd.push(ch);off+=lh.length+sz;}"
    "const cdSz=cd.reduce((a,b)=>a+b.length,0),eocd=new Uint8Array(22),ev=new DataView(eocd.buffer);"
    "ev.setUint32(0,0x06054b50,true);ev.setUint16(8,list.length,true);ev.setUint16(10,list.length,true);ev.setUint32(12,cdSz,true);ev.setUint32(16,off,true);"
    "const a=document.createElement('a');a.href=URL.createObjectURL(new Blob([...parts,...cd,eocd],{type:'application/zip'}));a.download='spiffs_files.zip';a.click();"
    "}finally{btn.disabled=false;btn.innerText='Pobierz wszystkie (.zip)';}}"

    "function loadOtaInfo(){fetch('/ota_info').then(r=>r.json()).then(d=>{"
    "document.getElementById('ota_info').innerHTML='<b>Aktywna partycja:</b> <span style=\"color:#00e676\">'+d.active_part+'</span> (kompilacja: '+d.active_dt+')<br><b>Nieaktywna partycja:</b> <span style=\"color:#ffb74d\">'+d.inactive_part+'</span> (kompilacja: '+d.inactive_dt+')';});}"
    "window.onload=()=>{loadList();loadOtaInfo();};"
    "</script><div class='card'><h3>5. Informacje o partycjach OTA</h3><div id='ota_info'>Ladowanie...</div></div></body></html>";

// Pomocnicza funkcja dekodujaca nazwe pliku z parametru URL ?name=...
static bool wm_get_filename_param(httpd_req_t *req, char *out_path, size_t max_len)
{
    char query[128] = {0};
    char raw_name[96] = {0};
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK)
        return false;
    if (httpd_query_key_value(query, "name", raw_name, sizeof(raw_name)) != ESP_OK)
        return false;

    // Proste dekodowanie %20 itp. + zabezpieczenie przed '..'
    char decoded[96] = {0};
    size_t j = 0;
    for (size_t i = 0; raw_name[i] && j < sizeof(decoded) - 1; i++)
    {
        if (raw_name[i] == '%' && raw_name[i + 1] && raw_name[i + 2])
        {
            char hex[3] = {raw_name[i + 1], raw_name[i + 2], 0};
            decoded[j++] = (char)strtol(hex, NULL, 16);
            i += 2;
        }
        else
        {
            decoded[j++] = (raw_name[i] == '+') ? ' ' : raw_name[i];
        }
    }
    if (strstr(decoded, "..") != NULL || strlen(decoded) == 0)
        return false;

    snprintf(out_path, max_len, "%s/%s", WM_SPIFFS_BASE, decoded[0] == '/' ? decoded + 1 : decoded);
    return true;
}

// GET / -> Strona glowna
static esp_err_t wm_index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_send(req, WM_HTML, HTTPD_RESP_USE_STRLEN);
}
// GET /ota_info -> Zwraca aktywna i nieaktywna partycje OTA wraz z datami kompilacji
static esp_err_t wm_ota_info_handler(httpd_req_t *req)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);

    esp_app_desc_t run_desc = {};
    char run_dt[48] = "nieznana";
    if (running && esp_ota_get_partition_description(running, &run_desc) == ESP_OK)
    {
        snprintf(run_dt, sizeof(run_dt), "%s %s", run_desc.date, run_desc.time);
    }

    esp_app_desc_t next_desc = {};
    char next_dt[48] = "pusta / brak obrazu";
    if (next && esp_ota_get_partition_description(next, &next_desc) == ESP_OK)
    {
        snprintf(next_dt, sizeof(next_dt), "%s %s", next_desc.date, next_desc.time);
    }

    char json[256];
    snprintf(json, sizeof(json),
             "{\"active_part\":\"%s\",\"active_dt\":\"%s\",\"inactive_part\":\"%s\",\"inactive_dt\":\"%s\"}",
             running ? running->label : "brak", run_dt,
             next ? next->label : "brak", next_dt);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, json, HTTPD_RESP_USE_STRLEN);
}

// 1. POST /ota_app -> Aktualizacja firmware
static esp_err_t wm_ota_app_handler(httpd_req_t *req)
{
    esp_ota_handle_t ota_handle = 0;
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Brak partycji OTA");
        return ESP_FAIL;
    }
    set_brightness(0);
    if (esp_ota_begin(part, OTA_WITH_SEQUENTIAL_WRITES, &ota_handle) != ESP_OK)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Blad ota_begin");
        restore_brightness();
        return ESP_FAIL;
    }

    const size_t BUF_SZ = 16384;
    char *buf = (char *)malloc(BUF_SZ);

    if (!buf)
        buf = (char *)malloc(4096);

    if (!buf)
    {
        esp_ota_abort(ota_handle);
        return ESP_FAIL;
    }

    int rem = req->content_len;
    while (rem > 0)
    {
        int r = httpd_req_recv(req, buf, MIN(rem, (int)BUF_SZ));
        if (r <= 0)
        {
            if (r == HTTPD_SOCK_ERR_TIMEOUT)
                continue;
            free(buf);
            esp_ota_abort(ota_handle);
            return ESP_FAIL;
        }
        if (esp_ota_write(ota_handle, buf, r) != ESP_OK)
        {
            free(buf);
            restore_brightness();
            esp_ota_abort(ota_handle);
            return ESP_FAIL;
        }
        rem -= r;
    }
    free(buf);

    if (esp_ota_end(ota_handle) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Nieprawidlowy plik .bin");
        restore_brightness();
        return ESP_FAIL;
    }

    httpd_resp_sendstr(req, "Restart za 1s...");
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_wifi_stop();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_restart();
    return ESP_OK;
}

// 2. POST /ota_spiffs -> Wgranie calego obrazu partycji SPIFFS
static esp_err_t wm_ota_spiffs_handler(httpd_req_t *req)
{
    const esp_partition_t *part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, WM_SPIFFS_PART);
    if (!part || req->content_len > part->size)
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Zly rozmiar lub brak partycji storage");
        return ESP_FAIL;
    }

    // Odmontowujemy SPIFFS przed nadpisaniem surowej partycji
    set_brightness(0);

    esp_vfs_spiffs_unregister(WM_SPIFFS_PART);
    esp_partition_erase_range(part, 0, part->size);

    const size_t BUF_SZ = 16384;
    char *buf = (char *)malloc(BUF_SZ);

    if (!buf)
        buf = (char *)malloc(4096);
    if (!buf)
    {
        restore_brightness();
        return ESP_FAIL;
    }

    size_t offset = 0;
    int rem = req->content_len;
    while (rem > 0)
    {
        int r = httpd_req_recv(req, buf, MIN(rem, (int)BUF_SZ));
        if (r <= 0)
        {
            if (r == HTTPD_SOCK_ERR_TIMEOUT)
                continue;
            free(buf);
            return ESP_FAIL;
        }
        esp_partition_write(part, offset, buf, r);
        offset += r;
        rem -= r;
    }
    free(buf);

    // Ponowne zamontowanie SPIFFS
    esp_vfs_spiffs_conf_t conf = {
        .base_path = WM_SPIFFS_BASE,
        .partition_label = WM_SPIFFS_PART,
        .max_files = 10,
        .format_if_mount_failed = true};
    esp_vfs_spiffs_register(&conf);
    restore_brightness();

    httpd_resp_sendstr(req, "Cala partycja SPIFFS zaktualizowana!");
    return ESP_OK;
}
static esp_err_t wm_spiffs_dump_handler(httpd_req_t *req)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, "storage");
    if (!p)
        return ESP_FAIL;
    httpd_resp_set_type(req, "application/octet-stream");
    char *b = (char *)malloc(4096);
    for (size_t off = 0; off < p->size; off += 4096)
    {
        esp_partition_read(p, off, b, 4096);
        httpd_resp_send_chunk(req, b, 4096);
    }
    free(b);
    return httpd_resp_send_chunk(req, NULL, 0);
}

// 3. POST /spiffs_upload?name=plik.txt -> Dodanie lub nadpisanie pojedynczego pliku
static esp_err_t wm_spiffs_upload_handler(httpd_req_t *req)
{
    char filepath[128];
    if (!wm_get_filename_param(req, filepath, sizeof(filepath)))
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Brak poprawnej nazwy pliku");
        return ESP_FAIL;
    }

    FILE *f = fopen(filepath, "wb");
    if (!f)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Nie mozna otworzyc pliku do zapisu");
        return ESP_FAIL;
    }

    char *buf = (char *)malloc(4096);
    if (!buf)
    {
        fclose(f);
        return ESP_FAIL;
    }

    int rem = req->content_len;
    while (rem > 0)
    {
        int r = httpd_req_recv(req, buf, MIN(rem, 4096));
        if (r <= 0)
        {
            if (r == HTTPD_SOCK_ERR_TIMEOUT)
                continue;
            free(buf);
            fclose(f);
            return ESP_FAIL;
        }
        fwrite(buf, 1, r, f);
        rem -= r;
    }
    free(buf);
    fclose(f);

    httpd_resp_sendstr(req, "Plik zapisany w SPIFFS!");
    return ESP_OK;
}

// 4. GET /spiffs_list -> Zwraca liste plikow JSON [{"name":"a.txt","size":123},...]
static esp_err_t wm_spiffs_list_handler(httpd_req_t *req)
{
    DIR *dir = opendir(WM_SPIFFS_BASE);
    if (!dir)
    {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Blad otwarcia /spiffs");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");

    struct dirent *ent;
    struct stat st;
    char fullpath[300];
    char json_item[350];
    bool first = true;
    while ((ent = readdir(dir)) != NULL)
    {
        if (ent->d_type == DT_DIR)
            continue;
        snprintf(fullpath, sizeof(fullpath), "%s/%s", WM_SPIFFS_BASE, ent->d_name);
        size_t fsize = (stat(fullpath, &st) == 0) ? st.st_size : 0;
        // POPRAWNIE (z backslashami \"):
        snprintf(json_item, sizeof(json_item), "%s{\"name\":\"%s\",\"size\":%u}",
                 first ? "" : ",", ent->d_name, (unsigned int)fsize);
        httpd_resp_sendstr_chunk(req, json_item);
        first = false;
    }
    closedir(dir);
    httpd_resp_sendstr_chunk(req, "]");
    httpd_resp_sendstr_chunk(req, NULL);
    return ESP_OK;
}
// 5 i 6. GET & DELETE /spiffs_file?name=plik.txt -> Odczyt/Podglad lub Usuniecie pliku
static esp_err_t wm_spiffs_file_handler(httpd_req_t *req)
{
    char filepath[128];
    if (!wm_get_filename_param(req, filepath, sizeof(filepath)))
    {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Brak nazwy pliku");
        return ESP_FAIL;
    }
    if (req->method == HTTP_DELETE)
    {
        if (unlink(filepath) == 0)
        {
            httpd_resp_sendstr(req, "Usunieto");
            return ESP_OK;
        }
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Nie znaleziono pliku");
        return ESP_FAIL;
    }
    // HTTP_GET -> Wysyla zawartosc pliku do przegladarki
    FILE *f = fopen(filepath, "rb");
    if (!f)
    {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Brak pliku");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    char *buf = (char *)malloc(2048);
    size_t r;
    while ((r = fread(buf, 1, 2048, f)) > 0)
    {
        httpd_resp_send_chunk(req, buf, r);
    }
    free(buf);
    fclose(f);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}
// Start calego serwera WWW
static inline httpd_handle_t web_manager_start(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 10240;
    config.max_uri_handlers = 10;
    config.recv_wait_timeout = 30;
    config.send_wait_timeout = 30;
    config.lru_purge_enable = true;

    httpd_handle_t server = NULL;
    if (httpd_start(&server, &config) == ESP_OK)
    {
        httpd_uri_t u_idx = {.uri = "/", .method = HTTP_GET, .handler = wm_index_handler};
        httpd_uri_t u_app = {.uri = "/ota_app", .method = HTTP_POST, .handler = wm_ota_app_handler};
        httpd_uri_t u_spf = {.uri = "/ota_spiffs", .method = HTTP_POST, .handler = wm_ota_spiffs_handler};
        httpd_uri_t u_up = {.uri = "/spiffs_upload", .method = HTTP_POST, .handler = wm_spiffs_upload_handler};
        httpd_uri_t u_lst = {.uri = "/spiffs_list", .method = HTTP_GET, .handler = wm_spiffs_list_handler};
        httpd_uri_t u_getf = {.uri = "/spiffs_file", .method = HTTP_GET, .handler = wm_spiffs_file_handler};
        httpd_uri_t u_delf = {.uri = "/spiffs_file", .method = HTTP_DELETE, .handler = wm_spiffs_file_handler};
        httpd_uri_t u_dump = {.uri = "/spiffs_dump", .method = HTTP_GET, .handler = wm_spiffs_dump_handler};
        httpd_register_uri_handler(server, &u_idx);
        httpd_register_uri_handler(server, &u_app);
        httpd_register_uri_handler(server, &u_spf);
        httpd_register_uri_handler(server, &u_up);
        httpd_register_uri_handler(server, &u_lst);
        httpd_register_uri_handler(server, &u_getf);
        httpd_register_uri_handler(server, &u_delf);
        httpd_register_uri_handler(server, &u_dump);
        httpd_uri_t u_oinfo = {.uri = "/ota_info", .method = HTTP_GET, .handler = wm_ota_info_handler};
        httpd_register_uri_handler(server, &u_oinfo);
        ESP_LOGI(WM_TAG, "Web Manager uruchomiony!");
    }
    return server;
}
// Zatwierdzenie aktualizacji po poprawnym starcie
static inline void web_manager_confirm_valid(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(running, &state) == ESP_OK && state == ESP_OTA_IMG_PENDING_VERIFY)
    {
        esp_ota_mark_app_valid_cancel_rollback();
    }
}