"""Compile actual SMB path/tree/reload callbacks with host status fakes."""
from pathlib import Path
import re,tempfile,os
from host_compile import compile_run
ROOT=Path(__file__).resolve().parents[1]
source=(ROOT/'main/smb_server.c').read_text()
functions=[]
for name in ('path_for','tree','service_tick'):
 match=re.search(r'static (?:bool|int|void) '+name+r'\([^;]*?\)\s*\{',source)
 end,depth=match.end(),1
 while depth:
  if source[end]=='{':depth+=1
  if source[end]=='}':depth-=1
  end+=1
 functions.append(source[match.start():end])
stub=r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "reader.h"
#ifdef __GNUC__
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#ifdef _WIN32
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif
typedef int fd_set;
struct smb2_server {int stop_requested;};
struct smb2_context {int unused;};
struct smb2_tree_connect_request {uint16_t *path;size_t path_length;};
struct smb2_tree_connect_reply {int share_type,maximal_access;};
#define SMB2_TREE_CONNECT 1
#define SMB2_STATUS_BAD_NETWORK_NAME 2
#define SMB2_SHARE_TYPE_DISK 3
static char share_root[160]="/sdcard/资料/照片";
static reader_smb_config_t service_config={"Photos_2026","/资料/照片"},desired;
static char service_password[17]="12345678";
static reader_settings_t credentials;
static storage_status_t storage;
static bool enabled=true;
static int error_reply(struct smb2_context*c,int cmd,int status){(void)c;(void)cmd;(void)status;return -1;}
void settings_get(reader_settings_t*out){*out=credentials;}
void settings_get_smb(reader_smb_config_t*out){*out=desired;}
void storage_get_status(storage_status_t*out){*out=storage;}
bool reader_smb_enabled(void){return enabled;}
'''
test=r'''
static int connect_share(const char *name){
 uint16_t path[80]={0};const char *host="\\\\192.168.4.1\\";size_t n=0;
 while(*host)path[n++]=(unsigned char)*host++;
 while(*name)path[n++]=(unsigned char)*name++;
 struct smb2_tree_connect_request req={path,n*2};struct smb2_tree_connect_reply rep={0};
 int result=tree(NULL,NULL,&req,&rep);if(!result)assert(rep.share_type==SMB2_SHARE_TYPE_DISK);return result;
}
int main(void){
 char path[256];assert(path_for("image.jpg",path));assert(!strcmp(path,"/sdcard/资料/照片/image.jpg"));
 assert(path_for(NULL,path));assert(!strcmp(path,share_root));
 assert(!path_for("../secret",path));assert(!path_for("..",path));assert(!path_for("sub/file",path));assert(!path_for("sub\\file",path));assert(!path_for("C:secret",path));
 assert(connect_share("photos_2026")==0);assert(connect_share("TFTEST")!=0);
 desired=service_config;strcpy(credentials.device_password,service_password);
 storage.mode=READER_WIFI;storage.fs_mounted=true;
 struct smb2_server server={0};service_tick(&server,NULL,NULL);assert(!server.stop_requested);
 strcpy(desired.share_name,"Other");service_tick(&server,NULL,NULL);assert(server.stop_requested);
 desired=service_config;server.stop_requested=0;strcpy(desired.directory,"/");service_tick(&server,NULL,NULL);assert(server.stop_requested);
 desired=service_config;server.stop_requested=0;strcpy(credentials.device_password,"NewPass88");service_tick(&server,NULL,NULL);assert(server.stop_requested);
 puts("PASS actual SMB callbacks: selected folder isolation, custom tree name, configuration/password reload");return 0;
}
'''
with tempfile.TemporaryDirectory(prefix='reader-smb-runtime-') as directory:
 out=Path(directory)
 for name in ('main/reader.h','tests/stubs/esp_err.h'):(out/Path(name).name).write_text((ROOT/name).read_text(),encoding='utf-8')
 src=out/'smb_runtime.c';src.write_text(stub+'\n'.join(functions)+test,encoding='utf-8')
 compile_run(src,out/('smb_runtime.exe' if os.name=='nt' else 'smb_runtime'))
