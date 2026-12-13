"""Run production settings.c against transactional NVS and mutex fakes."""
from pathlib import Path
import tempfile,re,os
from host_compile import compile_run
ROOT=Path(__file__).resolve().parents[1]
STUB=r'''
#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "reader.h"
#include "web_path.h"
typedef int SemaphoreHandle_t;
typedef int nvs_handle_t;
#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 1
#define ESP_ERR_INVALID_ARG 2
#define portMAX_DELAY 0
#define NVS_READWRITE 1
#define ESP_ERR_NVS_NOT_FOUND 12
#define ESP_ERR_INVALID_VERSION 13
static unsigned char stored[512],pending[512];
static size_t stored_size,pending_size;
static unsigned char smb_stored[512];static size_t smb_size;static int pending_smb;
static int fail_commit,held;
static int xSemaphoreCreateMutex(void){return 1;}
static void xSemaphoreTake(int l,int t){(void)l;(void)t;assert(!held);held=1;}
static void xSemaphoreGive(int l){(void)l;assert(held);held=0;}
static int nvs_flash_init(void){return ESP_OK;}
static int nvs_open(const char*n,int m,int*h){(void)n;(void)m;*h=1;return ESP_OK;}
static int nvs_get_blob(int h,const char*k,void*out,size_t*n){(void)h;size_t size=!strcmp(k,"smb_config")?smb_size:stored_size;unsigned char *data=!strcmp(k,"smb_config")?smb_stored:stored;if(!size)return ESP_ERR_NVS_NOT_FOUND;assert(*n>=size);memcpy(out,data,size);*n=size;return ESP_OK;}
static int nvs_set_blob(int h,const char*k,const void*v,size_t n){(void)h;pending_smb=!strcmp(k,"smb_config");assert(n<=sizeof(pending));memcpy(pending,v,n);pending_size=n;return ESP_OK;}
static int nvs_commit(int h){(void)h;if(fail_commit)return ESP_FAIL;if(pending_smb){memcpy(smb_stored,pending,pending_size);smb_size=pending_size;}else{memcpy(stored,pending,pending_size);stored_size=pending_size;}return ESP_OK;}
static size_t strlcpy(char*d,const char*s,size_t n){size_t l=strlen(s);if(n){size_t c=l<n-1?l:n-1;memcpy(d,s,c);d[c]=0;}return l;}
'''
TEST=r'''
int main(void){
 assert(settings_init()==ESP_OK);assert(!strcmp(current.value.device_password,"12345678"));
 assert(!settings_valid_password(NULL));assert(!settings_valid_password("1234567"));
 assert(!settings_valid_password("12345678901234567"));assert(!settings_valid_password("1234 678"));
 assert(!settings_valid_password("1234567\n"));assert(!settings_valid_password("密码12345678"));
 assert(settings_set_password("Abcd!234")==ESP_OK);assert(!held);
 assert(settings_init()==ESP_OK);assert(!strcmp(current.value.device_password,"Abcd!234"));
 fail_commit=1;assert(settings_set_password("abcdefgh")!=ESP_OK);assert(!held);
 assert(!strcmp(current.value.device_password,"Abcd!234"));fail_commit=0;
 assert(settings_set_password("bad")==ESP_ERR_INVALID_ARG);assert(!held);
 settings_blob_t legacy=current;legacy.schema=4;strcpy(legacy.value.device_password,"ABCDEFGHIJKLMNOP");
 strcpy(legacy.value.wifi_ssid,"SavedRouter");legacy.value.display.dark_theme=true;
 legacy.value.display.x_offset=24;legacy.value.display.rotation=270;
 memcpy(stored,&legacy,sizeof(legacy));stored_size=sizeof(legacy);
 assert(settings_init()==ESP_OK);assert(!strcmp(current.value.device_password,"12345678"));
 assert(!strcmp(current.value.wifi_ssid,"SavedRouter"));
 /* The OLED ignores the TFT geometry: migration resets the display profile. */
 assert(!current.value.display.dark_theme);assert(current.value.display.x_offset==0);
 assert(current.value.display.rotation==0);assert(current.value.display.brightness==100);
 assert(settings_set_password("NewPass!5678")==ESP_OK);
 assert(settings_init()==ESP_OK);assert(!strcmp(current.value.device_password,"NewPass!5678"));
 reader_smb_config_t smb;settings_get_smb(&smb);
 assert(!strcmp(smb.share_name,"TFTEST"));assert(!strcmp(smb.directory,"/smb-test"));
 strcpy(smb.share_name,"Photos_2026");strcpy(smb.directory,"/资料/照片");
 assert(settings_set_smb(&smb)==ESP_OK);assert(!held);
 assert(settings_init()==ESP_OK);settings_get_smb(&smb);
 assert(!strcmp(smb.share_name,"Photos_2026"));assert(!strcmp(smb.directory,"/资料/照片"));
 assert(!strcmp(current.value.device_password,"NewPass!5678"));
 fail_commit=1;strcpy(smb.directory,"/Other");assert(settings_set_smb(&smb)!=ESP_OK);assert(!held);
 settings_get_smb(&smb);assert(!strcmp(smb.directory,"/资料/照片"));fail_commit=0;
 strcpy(smb.directory,"/");assert(settings_valid_smb(&smb));
 const char *bad_dirs[]={"relative","/../secret","/foo/../bar","/foo/","/foo//bar","/foo.","/bad:name"};
 for(size_t i=0;i<sizeof(bad_dirs)/sizeof(bad_dirs[0]);i++){strcpy(smb.directory,bad_dirs[i]);assert(!settings_valid_smb(&smb));}
 strcpy(smb.directory,"/Valid");strcpy(smb.share_name,"Bad Share");assert(!settings_valid_smb(&smb));
 memset(smb.share_name,'a',sizeof(smb.share_name));assert(!settings_valid_smb(&smb));
 puts("PASS SMB config: defaults, independent NVS persistence, Unicode/root directories, traversal rejection, failed commit preserves live config");
 puts("PASS settings: default password, schema migration, custom password reboot persistence, invalid input and failed NVS commit");
 return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='reader-settings-') as directory:
 out=Path(directory)
 for source in ('main/reader.h','main/web_path.h','tests/stubs/esp_err.h'):(out/Path(source).name).write_text((ROOT/source).read_text(),encoding='utf-8')
 production=(ROOT/'main/settings.c').read_text()
 production=re.sub(r'^#include[^\n]*\n','',production,flags=re.M)
 source=out/'settings_test.c';source.write_text(STUB+production+TEST,encoding='utf-8')
 compile_run(source,out/('settings_test.exe' if os.name=='nt' else 'settings_test'))
