/* Small FAT backend for libsmb2's server callback API.
 * Test firmware only: no USB MSC, no share browsing RPC. Paths are mapped
 * beneath the configured share root; "..", drive letters and invalid FAT
 * characters are rejected. Files still use 32-bit VFS offsets (~2 GiB). */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <stdbool.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "reader.h"
#include "file_replace.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "smb2/smb2.h"
#include "smb2/libsmb2.h"
#include "smb2/libsmb2-raw.h"
#include "smb2/smb2-errors.h"

#define MAX_HANDLES 8
#define IO_LIMIT 65536
static const char *TAG="smb_fat";
static char share_root[sizeof(READER_MOUNT) + 121];
static reader_smb_config_t service_config;
static const char *volume_root;
static uint64_t sequence=1;
typedef struct {
    struct smb2_context *owner;
    uint64_t token;
    int fd;
    DIR *dir;
    bool delete_on_close;
    bool writable;
    char path[256];
} handle_t;
static handle_t handles[MAX_HANDLES];
static struct smb2_server server;
static unsigned reads,writes,opens;
extern int smb2_request_is_related(struct smb2_context *ctx);
static struct smb2_context *compound_owner;
static uint64_t compound_token;
static SemaphoreHandle_t service_done;
static volatile bool service_running;
static portMUX_TYPE service_lock = portMUX_INITIALIZER_UNLOCKED;
static bool service_enabled = true;
static char service_password[READER_PASSWORD_LEN+1];

static int error_reply(struct smb2_context *ctx,int command,uint32_t status)
{
    struct smb2_error_reply rep={0};
    struct smb2_pdu *p=smb2_cmd_error_reply_async(ctx,&rep,command,status,NULL,NULL);
    if(!p)return -1;
    smb2_set_pdu_message_id(ctx,p,smb2_get_last_request_message_id(ctx));
    smb2_queue_pdu(ctx,p);return 1;
}
static uint32_t errno_status(void)
{
    switch(errno){case ENOENT:return SMB2_STATUS_OBJECT_NAME_NOT_FOUND;
    case EEXIST:return SMB2_STATUS_OBJECT_NAME_COLLISION;
    case EACCES:case EPERM:return SMB2_STATUS_ACCESS_DENIED;
    case ENOSPC:return SMB2_STATUS_DISK_FULL;
    default:return SMB2_STATUS_UNSUCCESSFUL;}
}
static bool component_valid(const char *name, size_t length)
{
    if(length==0 || length>255)return false;
    if((length==1 && name[0]=='.') || (length==2 && name[0]=='.' && name[1]=='.'))return false;
    for(size_t i=0;i<length;i++){
        unsigned char c=(unsigned char)name[i];
        if(c<0x20 || c==0x7f)return false;
        if(strchr("\"*/:<>?|",c))return false;
    }
    return true;
}
static bool path_for(const char *name,char out[256])
{
    if(!name)name="";
    size_t length=strlen(share_root);
    if(length>=255)return false;
    memcpy(out,share_root,length);
    // SMB names are relative to the share root. Some clients send a leading
    // separator for the root itself; ".." is still rejected per component.
    while(*name=='/' || *name=='\\')name++;
    if(!*name){out[length]=0;return true;}
    for(const char *part=name;;){
        const char *end=part;
        while(*end && *end!='/' && *end!='\\')end++;
        size_t count=(size_t)(end-part);
        if(!component_valid(part,count))return false;
        if(length+1+count>=256)return false;
        out[length++]='/';
        memcpy(out+length,part,count);
        length+=count;
        if(!*end)break;
        part=end+1;
    }
    out[length]=0;
    return true;
}
static handle_t *lookup(struct smb2_context *ctx,const uint8_t id[16])
{
    uint64_t token=0;memcpy(&token,id,8);
    // Related compound requests refer to the preceding CREATE with an all-FF ID.
    if(token==UINT64_MAX){
        if(!smb2_request_is_related(ctx) || compound_owner!=ctx || !compound_token)return NULL;
        for(int i=8;i<16;i++)if(id[i]!=0xff)return NULL;
        token=compound_token;
    }
    for(int i=0;i<MAX_HANDLES;i++)if(handles[i].owner==ctx && handles[i].token==token)return &handles[i];
    return NULL;
}
static void release(handle_t *h)
{
    bool directory=h->dir!=NULL;
    if(h->dir)closedir(h->dir);
    if(h->fd>=0)close(h->fd);
    if(h->delete_on_close){
        if(directory)rmdir(h->path);
        else unlink(h->path);
    }
    memset(h,0,sizeof(*h));h->fd=-1;
}
static int destroyed(struct smb2_server *s,struct smb2_context *ctx)
{
    for(int i=0;i<MAX_HANDLES;i++)if(handles[i].owner==ctx)release(&handles[i]);
    return 0;
}
static int authorize(struct smb2_server *s,struct smb2_context *ctx,const char *user,const char *domain,const char *workstation)
{
    if(!user || strcmp(user,"esp32"))return -1;
    smb2_set_password(ctx,service_password);return 0;
}
static int session(struct smb2_server *s,struct smb2_context *ctx)
{
    ESP_LOGI(TAG,"Authenticated session, dialect=0x%04x",smb2_get_dialect(ctx));return 0;
}
static int noop(struct smb2_server *s,struct smb2_context *ctx){return 0;}
static int tree(struct smb2_server *s,struct smb2_context *ctx,struct smb2_tree_connect_request *req,struct smb2_tree_connect_reply *rep)
{
    // req->path is UTF16-LE, whereas create names are decoded UTF8.
    char tail[32]={0};size_t count=req->path_length/2,start=0;
    for(size_t i=0;i<count;i++)if(req->path[i]=='\\')start=i+1;
    size_t n=count-start;if(n>=sizeof(tail))return error_reply(ctx,SMB2_TREE_CONNECT,SMB2_STATUS_BAD_NETWORK_NAME);
    for(size_t i=0;i<n;i++){if(req->path[start+i]>127)return error_reply(ctx,SMB2_TREE_CONNECT,SMB2_STATUS_BAD_NETWORK_NAME);tail[i]=(char)req->path[start+i];}
    if(strcasecmp(tail,service_config.share_name))return error_reply(ctx,SMB2_TREE_CONNECT,SMB2_STATUS_BAD_NETWORK_NAME);
    rep->share_type=SMB2_SHARE_TYPE_DISK;rep->maximal_access=0x001f01ff;return 0;
}
static int untree(struct smb2_server *s,struct smb2_context *ctx,uint32_t tree_id){return 0;}
static int create_file(struct smb2_server *s,struct smb2_context *ctx,struct smb2_create_request *req,struct smb2_create_reply *rep)
{
    compound_owner=ctx;compound_token=0;
    char path[256];if(!path_for(req->name,path))return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_ACCESS_DENIED);
    handle_t *h=NULL;for(int i=0;i<MAX_HANDLES;i++)if(!handles[i].owner){h=&handles[i];break;}
    if(!h)return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_TOO_MANY_OPENED_FILES);
    struct stat st;bool exists=stat(path,&st)==0;bool root=!req->name || !*req->name;
    bool want_dir=(req->create_options&1)!=0 || (exists && S_ISDIR(st.st_mode));
    memset(h,0,sizeof(*h));h->fd=-1;
    if(root){
        if(!exists || !S_ISDIR(st.st_mode))return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_OBJECT_NAME_NOT_FOUND);
        h->dir=opendir(path);if(!h->dir)return error_reply(ctx,SMB2_CREATE,errno_status());
    }
    else if(want_dir){
        if(exists && !S_ISDIR(st.st_mode))return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_NOT_A_DIRECTORY);
        if(exists){
            // Opening an existing directory: CREATE/OVERWRITE/SUPERSEDE are collisions.
            if(req->create_disposition!=1 && req->create_disposition!=3)return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_OBJECT_NAME_COLLISION);
        } else {
            if(req->create_disposition==1 || req->create_disposition==4)return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_OBJECT_NAME_NOT_FOUND);
            if(mkdir(path,0777)!=0)return error_reply(ctx,SMB2_CREATE,errno_status());
        }
        h->dir=opendir(path);if(!h->dir)return error_reply(ctx,SMB2_CREATE,errno_status());
        h->delete_on_close=(req->create_options&0x1000)!=0;
    }
    else {
        bool want_write=(req->desired_access & (0x2u|0x4u|0x40000000u|0x10000000u))!=0;
        int flags=want_write?O_RDWR:O_RDONLY;
        switch(req->create_disposition){
        case 0:flags=O_RDWR|O_CREAT|O_TRUNC;break; // SUPERSEDE
        case 1:break; // OPEN
        case 2:flags=O_RDWR|O_CREAT|O_EXCL;break;
        case 3:flags=O_RDWR|O_CREAT;break;
        case 4:flags=O_RDWR|O_TRUNC;break;
        case 5:flags=O_RDWR|O_CREAT|O_TRUNC;break;
        default:return error_reply(ctx,SMB2_CREATE,SMB2_STATUS_INVALID_PARAMETER);}
        h->fd=open(path,flags,0666);if(h->fd<0)return error_reply(ctx,SMB2_CREATE,errno_status());
        h->writable=(flags&O_ACCMODE)!=O_RDONLY;
        if(fstat(h->fd,&st)!=0){close(h->fd);h->fd=-1;return error_reply(ctx,SMB2_CREATE,errno_status());}
        h->delete_on_close=(req->create_options&0x1000)!=0;
    }
    bool directory=h->dir!=NULL;
    h->owner=ctx;h->token=sequence++;strcpy(h->path,path);
    if(smb2_pdu_is_compound(ctx))compound_token=h->token;
    memcpy(rep->file_id,&h->token,8);memcpy(rep->file_id+8,&h->token,8);
    rep->file_attributes=directory?SMB2_FILE_ATTRIBUTE_DIRECTORY:SMB2_FILE_ATTRIBUTE_NORMAL;
    rep->create_action=exists?1:2;rep->end_of_file=directory?0:st.st_size;rep->allocation_size=directory?0:((st.st_size+511)/512)*512;
    opens++;ESP_LOGI(TAG,"OPEN %s%s token=%llu",req->name?req->name:"",directory?" (dir)":"",(unsigned long long)h->token);return 0;
}
static int close_file(struct smb2_server *s,struct smb2_context *ctx,struct smb2_close_request *req,struct smb2_close_reply *rep)
{
    handle_t *h=lookup(ctx,req->file_id);if(!h)return error_reply(ctx,SMB2_CLOSE,SMB2_STATUS_INVALID_HANDLE);
    release(h);return 0;
}
static int flush_file(struct smb2_server *s,struct smb2_context *ctx,struct smb2_flush_request *req)
{
    handle_t *h=lookup(ctx,req->file_id);if(!h)return error_reply(ctx,SMB2_FLUSH,SMB2_STATUS_INVALID_HANDLE);
    if(h->fd>=0 && fsync(h->fd)){return error_reply(ctx,SMB2_FLUSH,errno_status());}
    return 0;
}
static int read_file(struct smb2_server *s,struct smb2_context *ctx,struct smb2_read_request *req,struct smb2_read_reply *rep)
{
    handle_t *h=lookup(ctx,req->file_id);if(!h || h->fd<0)return error_reply(ctx,SMB2_READ,SMB2_STATUS_INVALID_HANDLE);
    if(req->length>IO_LIMIT || req->offset>INT32_MAX ||
       req->length>(uint64_t)INT32_MAX-req->offset)return error_reply(ctx,SMB2_READ,SMB2_STATUS_INVALID_PARAMETER);
    uint8_t *data=malloc(req->length?req->length:1);if(!data)return error_reply(ctx,SMB2_READ,SMB2_STATUS_INSUFFICIENT_RESOURCES);
    ssize_t n=pread(h->fd,data,req->length,(off_t)req->offset);
    if(n<0){free(data);return error_reply(ctx,SMB2_READ,errno_status());}
    if(n==0 && req->length){free(data);return error_reply(ctx,SMB2_READ,SMB2_STATUS_END_OF_FILE);}
    rep->data=data;rep->data_length=n;reads++;traffic_record_wifi_tx(n);return 0; // PDU owns/free()s data
}
static int write_file(struct smb2_server *s,struct smb2_context *ctx,struct smb2_write_request *req,struct smb2_write_reply *rep)
{
    handle_t *h=lookup(ctx,req->file_id);if(!h || h->fd<0)return error_reply(ctx,SMB2_WRITE,SMB2_STATUS_INVALID_HANDLE);
    if(req->length>IO_LIMIT || req->offset>INT32_MAX ||
       req->length>(uint64_t)INT32_MAX-req->offset)return error_reply(ctx,SMB2_WRITE,SMB2_STATUS_INVALID_PARAMETER);
    ssize_t n=pwrite(h->fd,req->buf,req->length,(off_t)req->offset);
    if(n<0)return error_reply(ctx,SMB2_WRITE,errno_status());
    if((req->flags&1) && fsync(h->fd))return error_reply(ctx,SMB2_WRITE,errno_status());
    rep->count=n;writes++;traffic_record_wifi_rx(n);return 0;
}
static void fill_basic(struct smb2_file_basic_info *b,const struct stat *st,bool dir)
{
    memset(b,0,sizeof(*b));b->creation_time.tv_sec=st->st_mtime;b->last_access_time.tv_sec=st->st_mtime;
    b->last_write_time.tv_sec=st->st_mtime;b->change_time.tv_sec=st->st_mtime;
    b->file_attributes=dir?SMB2_FILE_ATTRIBUTE_DIRECTORY:SMB2_FILE_ATTRIBUTE_NORMAL;
}
static int query_info(struct smb2_server *s,struct smb2_context *ctx,struct smb2_query_info_request *req,struct smb2_query_info_reply *rep)
{
    handle_t *h=lookup(ctx,req->file_id);if(!h)return error_reply(ctx,SMB2_QUERY_INFO,SMB2_STATUS_INVALID_HANDLE);
    struct stat st;if(stat(h->path,&st))return error_reply(ctx,SMB2_QUERY_INFO,errno_status());
    bool dir=h->dir!=NULL;
    static union {uint64_t internal;struct smb2_file_basic_info basic;struct smb2_file_standard_info standard;struct smb2_file_all_info all;
        struct smb2_file_network_open_info network;struct smb2_file_attribute_tag_info tag;
        struct smb2_file_fs_size_info size;struct smb2_file_fs_full_size_info full;
        struct smb2_file_fs_attribute_info attr;struct smb2_file_fs_device_info device;
        struct smb2_file_fs_volume_info volume;} out;
    memset(&out,0,sizeof(out));rep->output_buffer=(uint8_t*)&out;
    if(req->info_type==SMB2_0_INFO_FILE){
        struct smb2_file_basic_info b;fill_basic(&b,&st,dir);
        struct smb2_file_standard_info standard={.allocation_size=dir?0:((st.st_size+511)/512)*512,.end_of_file=dir?0:st.st_size,.number_of_links=1,.directory=dir,.delete_pending=h->delete_on_close};
        switch(req->file_info_class){
        case SMB2_FILE_INTERNAL_INFORMATION:out.internal=h->token;rep->output_buffer_length=8;break;
        case SMB2_FILE_BASIC_INFORMATION:out.basic=b;rep->output_buffer_length=sizeof(out.basic);break;
        case SMB2_FILE_STANDARD_INFORMATION:out.standard=standard;rep->output_buffer_length=sizeof(out.standard);break;
        case SMB2_FILE_ALL_INFORMATION:out.all.basic=b;out.all.standard=standard;out.all.index_number=h->token;out.all.access_flags=0x001f01ff;out.all.name=(uint8_t*)h->path;rep->output_buffer_length=sizeof(out.all);break;
        case SMB2_FILE_ATTRIBUTE_TAG_INFORMATION:out.tag.file_attributes=b.file_attributes;rep->output_buffer_length=sizeof(out.tag);break;
        case SMB2_FILE_NETWORK_OPEN_INFORMATION:out.network.creation_time=b.creation_time;out.network.last_access_time=b.last_access_time;out.network.last_write_time=b.last_write_time;out.network.change_time=b.change_time;out.network.end_of_file=standard.end_of_file;out.network.allocation_size=standard.allocation_size;out.network.file_attributes=b.file_attributes;rep->output_buffer_length=sizeof(out.network);break;
        default:rep->output_buffer_length=-1;break;}
    } else if(req->info_type==SMB2_0_INFO_FILESYSTEM){
        uint64_t total=0,available=0;if(esp_vfs_fat_info(volume_root,&total,&available)!=ESP_OK)return error_reply(ctx,SMB2_QUERY_INFO,SMB2_STATUS_UNSUCCESSFUL);
        switch(req->file_info_class){
        case SMB2_FILE_FS_SIZE_INFORMATION:out.size=(struct smb2_file_fs_size_info){total/512,available/512,1,512};rep->output_buffer_length=sizeof(out.size);break;
        case SMB2_FILE_FS_FULL_SIZE_INFORMATION:out.full=(struct smb2_file_fs_full_size_info){total/512,available/512,available/512,1,512};rep->output_buffer_length=sizeof(out.full);break;
        case SMB2_FILE_FS_ATTRIBUTE_INFORMATION:out.attr.filesystem_attributes=2;out.attr.maximum_component_name_length=120;out.attr.filesystem_name=(uint8_t*)"FAT";out.attr.filesystem_name_length=6;rep->output_buffer_length=sizeof(out.attr);break;
        case SMB2_FILE_FS_DEVICE_INFORMATION:out.device.device_type=FILE_DEVICE_DISK;rep->output_buffer_length=sizeof(out.device);break;
        case SMB2_FILE_FS_VOLUME_INFORMATION:out.volume.volume_serial_number=0x534d4232;out.volume.volume_label=(uint8_t*)service_config.share_name;out.volume.volume_label_length=strlen(service_config.share_name)*2;rep->output_buffer_length=sizeof(out.volume);break;
        default:rep->output_buffer_length=-1;break;}
    }else rep->output_buffer_length=-1;
    return 0;
}
static int query_dir(struct smb2_server *s,struct smb2_context *ctx,struct smb2_query_directory_request *req,struct smb2_query_directory_reply *rep)
{
    handle_t *h=lookup(ctx,req->file_id);if(!h || !h->dir)return error_reply(ctx,SMB2_QUERY_DIRECTORY,SMB2_STATUS_INVALID_HANDLE);
    ESP_LOGI(TAG,"QUERY_DIR class=%u",req->file_information_class);
    switch(req->file_information_class){
    case SMB2_FILE_DIRECTORY_INFORMATION:case SMB2_FILE_FULL_DIRECTORY_INFORMATION:
    case SMB2_FILE_BOTH_DIRECTORY_INFORMATION:case SMB2_FILE_NAMES_INFORMATION:
    case SMB2_FILE_ID_BOTH_DIRECTORY_INFORMATION:case SMB2_FILE_ID_FULL_DIRECTORY_INFORMATION:break;
    default:return error_reply(ctx,SMB2_QUERY_DIRECTORY,SMB2_STATUS_NOT_SUPPORTED);}
    if(req->flags&1)rewinddir(h->dir);
    struct dirent *e;
    while((e=readdir(h->dir))){
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
        static char name[256];if(strlen(e->d_name)>=sizeof(name))continue;strcpy(name,e->d_name);
        if(req->name && *req->name && strcmp(req->name,"*") && strcmp(req->name,"*.*") && strcasecmp(req->name,name))continue;
        char path[256];int path_len=snprintf(path,sizeof(path),"%s/%s",h->path,name);
        if(path_len<0 || path_len>=sizeof(path))continue;
        struct stat st;if(stat(path,&st))continue;
        static union {uint64_t alignment;uint8_t raw[(sizeof(struct smb2_fileidbothdirectoryinformation)+7)&~7];} data;
        memset(&data,0,sizeof(data));struct smb2_fileidbothdirectoryinformation *entry=(void*)data.raw;
        bool is_dir=S_ISDIR(st.st_mode);
        entry->name=name;entry->file_attributes=is_dir?SMB2_FILE_ATTRIBUTE_DIRECTORY:SMB2_FILE_ATTRIBUTE_NORMAL;
        entry->end_of_file=is_dir?0:st.st_size;entry->allocation_size=is_dir?0:((st.st_size+511)/512)*512;
        entry->file_id=1;entry->last_write_time.tv_sec=st.st_mtime;
        rep->output_buffer=data.raw;rep->output_buffer_length=sizeof(data.raw);return 0;
    }
    rep->output_buffer=NULL;rep->output_buffer_length=0;return 0;
}
static int set_info(struct smb2_server *s,struct smb2_context *ctx,struct smb2_set_info_request *req)
{
    const uint8_t *raw=req->input_data;
    handle_t *h=lookup(ctx,req->file_id);if(!h)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_INVALID_HANDLE);
    if(req->info_type!=SMB2_0_INFO_FILE)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_NOT_SUPPORTED);
    switch(req->file_info_class){
    case SMB2_FILE_BASIC_INFORMATION:return 0; // test backend ignores Windows timestamp/attribute updates
    case SMB2_FILE_END_OF_FILE_INFORMATION:{uint64_t size=0;
        if(!raw || req->buffer_length<8)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_INVALID_PARAMETER);
        for(int i=0;i<8;i++)size|=(uint64_t)raw[i]<<(8*i);
        if(size>INT32_MAX || h->fd<0)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_INVALID_PARAMETER);
        if(ftruncate(h->fd,size)){return error_reply(ctx,SMB2_SET_INFO,errno_status());}
        return 0;}
    case SMB2_FILE_DISPOSITION_INFORMATION:{if(!raw || req->buffer_length<1)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_INVALID_PARAMETER);
        if(h->dir && !strcasecmp(h->path,share_root))return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_ACCESS_DENIED);
        h->delete_on_close=raw[0]!=0;return 0;}
    case SMB2_FILE_RENAME_INFORMATION:{char next[256];
        if(!raw || req->buffer_length<20)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_INVALID_PARAMETER);
        uint32_t length=raw[16]|(uint32_t)raw[17]<<8|(uint32_t)raw[18]<<16|(uint32_t)raw[19]<<24;
        if(length>240 || (length&1) || length>req->buffer_length-20)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_INVALID_PARAMETER);
        for(int i=8;i<16;i++)if(raw[i])return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_NOT_SUPPORTED);
        uint16_t utf16[120];for(unsigned i=0;i<length/2;i++)utf16[i]=raw[20+i*2]|(uint16_t)raw[21+i*2]<<8;
        const char *name=smb2_utf16_to_utf8(utf16,length/2);
        bool valid=name && path_for(name,next);free((void*)name);
        if(!valid)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_ACCESS_DENIED);
        if(h->dir){
            if(!strcasecmp(h->path,next))return 0;
            if(!strcasecmp(h->path,share_root))return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_ACCESS_DENIED);
            struct stat target;
            if(stat(next,&target)==0)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_OBJECT_NAME_COLLISION);
            // Close the directory first so FatFs releases its open-entry lock.
            closedir(h->dir);h->dir=NULL;
            int rc=rename(h->path,next);
            int saved=errno;
            if(!rc)strcpy(h->path,next);
            h->dir=opendir(h->path);
            if(rc){errno=saved;return error_reply(ctx,SMB2_SET_INFO,errno_status());}
            if(!h->dir)return error_reply(ctx,SMB2_SET_INFO,errno_status());
            return 0;
        }
        struct stat st;
        bool replace = false;
        if (strcasecmp(h->path,next) && stat(next,&st)==0) {
            if(!raw[0])return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_OBJECT_NAME_COLLISION);
            if(!S_ISREG(st.st_mode))return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_ACCESS_DENIED);
            replace = true;
        }
        char backup[256];
        if(replace) {
            snprintf(backup,sizeof(backup),"%s/.tfreader-smb-%08lx-%08lx.bak",share_root,
                     (unsigned long)esp_random(),(unsigned long)esp_random());
            if(stat(backup,&st)==0 || errno!=ENOENT)return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_UNSUCCESSFUL);
        }
        // FatFs with FS_LOCK rejects renaming an open file; temporarily close it.
        if(h->fd>=0){
            if(fsync(h->fd))return error_reply(ctx,SMB2_SET_INFO,errno_status());
            int closed=close(h->fd);h->fd=-1;
            if(closed)return error_reply(ctx,SMB2_SET_INFO,errno_status());
        }
        bool retained=false;
        int rc=replace?file_replace(h->path,next,backup,&retained):rename(h->path,next);
        int saved_errno=errno;
        if(retained)ESP_LOGW(TAG,"Replacement backup retained: %s",backup);
        if(!rc)strcpy(h->path,next);
        h->fd=open(h->path,h->writable?O_RDWR:O_RDONLY);
        if(rc){errno=saved_errno;return error_reply(ctx,SMB2_SET_INFO,errno_status());}
        if(h->fd<0)return error_reply(ctx,SMB2_SET_INFO,errno_status());
        return 0;}
    default:return error_reply(ctx,SMB2_SET_INFO,SMB2_STATUS_NOT_SUPPORTED);}
}
static int ioctl_cmd(struct smb2_server *s,struct smb2_context *ctx,struct smb2_ioctl_request *req,struct smb2_ioctl_reply *rep)
{return error_reply(ctx,SMB2_IOCTL,SMB2_STATUS_NOT_SUPPORTED);}
static void client_error(struct smb2_context *ctx,const char *message){ESP_LOGW(TAG,"client: %s",message?message:"");}
static void new_client(struct smb2_context *ctx,void *data)
{smb2_set_version(ctx,SMB2_VERSION_0210);smb2_register_error_callback(ctx,client_error);ESP_LOGI(TAG,"TCP client accepted");}
static struct smb2_server_request_handlers handlers={
    .destruction_event=destroyed,.authorize_user=authorize,.session_established=session,
    .logoff_cmd=noop,.tree_connect_cmd=tree,.tree_disconnect_cmd=untree,
    .create_cmd=create_file,.close_cmd=close_file,.flush_cmd=flush_file,.read_cmd=read_file,.write_cmd=write_file,
    .ioctl_cmd=ioctl_cmd,.echo_cmd=noop,.cancel_cmd=noop,.query_directory_cmd=query_dir,.query_info_cmd=query_info,.set_info_cmd=set_info
};
static void service_tick(struct smb2_server *s,fd_set *rfds,fd_set *wfds)
{
    storage_status_t status;storage_get_status(&status);
    // A lease protects all open SMB handles until this task finishes cleanup.
    // Stop from inside the server task, never close a live descriptor cross-task.
    reader_settings_t credentials; settings_get(&credentials);
    bool password_changed = strcmp(service_password, credentials.device_password) != 0;
    memset(&credentials, 0, sizeof(credentials));
    reader_smb_config_t desired; settings_get_smb(&desired);
    if(password_changed || strcmp(desired.share_name, service_config.share_name) ||
       strcmp(desired.directory, service_config.directory)) s->stop_requested=1;
    if(!reader_smb_enabled() || status.mode!=READER_WIFI || !status.fs_mounted || status.ota_active)s->stop_requested=1;
}
static void service_task(void *arg)
{
    int rc=smb2_serve_port(&server,2,new_client,NULL);
    for(int i=0;i<MAX_HANDLES;i++)if(handles[i].owner)release(&handles[i]);
    compound_owner=NULL;compound_token=0;
    memset(service_password,0,sizeof(service_password));
    storage_release(false);
    ESP_LOGI(TAG,"SMB stopped; all file handles and storage lease released (rc=%d)",rc);
    service_running=false;xSemaphoreGive(service_done);vTaskDelete(NULL);
}
bool reader_smb_ready(void){return service_running && server.listener_ready;}
bool reader_smb_enabled(void) {
    portENTER_CRITICAL(&service_lock);
    bool enabled = service_enabled;
    portEXIT_CRITICAL(&service_lock);
    return enabled;
}
void reader_smb_set_enabled(bool enabled) {
    portENTER_CRITICAL(&service_lock);
    service_enabled = enabled;
    portEXIT_CRITICAL(&service_lock);
}
esp_err_t reader_smb_start(void)
{
    if(!reader_smb_enabled())return ESP_ERR_INVALID_STATE;
    if(service_running)return ESP_OK;
    if(!service_done){service_done=xSemaphoreCreateBinary();if(!service_done)return ESP_ERR_NO_MEM;}
    if(storage_acquire()!=ESP_OK)return ESP_ERR_INVALID_STATE;
    settings_get_smb(&service_config);
    snprintf(share_root,sizeof(share_root),"%s%s",READER_MOUNT,strcmp(service_config.directory,"/") ? service_config.directory : "");
    volume_root=READER_MOUNT;
    /* Only the historical default folder is created automatically. */
    if(!strcmp(service_config.directory,"/smb-test")) {
        if(mkdir(share_root,0777)!=0 && errno!=EEXIST){storage_release(false);return ESP_FAIL;}
    }
    struct stat directory_info;
    if(stat(share_root,&directory_info)!=0 || !S_ISDIR(directory_info.st_mode)) {
        storage_release(false); return ESP_ERR_NOT_FOUND;
    }
    reader_settings_t settings;settings_get(&settings);
    memcpy(service_password,settings.device_password,sizeof(service_password));memset(&settings,0,sizeof(settings));
    memset(&server,0,sizeof(server));memset(handles,0,sizeof(handles));
    for(int i=0;i<MAX_HANDLES;i++)handles[i].fd=-1;
    strcpy(server.hostname,"WIRELESS-TF");strcpy(server.domain,"WORKGROUP");
    server.handlers=&handlers;server.port=445;server.signing_enabled=1;server.allow_anonymous=0;
    server.extra_service=service_tick;
    server.max_read_size=IO_LIMIT;server.max_write_size=IO_LIMIT;server.max_transact_size=IO_LIMIT;
    xSemaphoreTake(service_done,0);service_running=true;
    if(xTaskCreate(service_task,"reader_smb",16384,NULL,4,NULL)!=pdPASS){
        service_running=false;memset(service_password,0,sizeof(service_password));storage_release(false);return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG,"Starting %s on TCP/445; directory %s; SMB2.1 user esp32; max file 2GiB (32-bit VFS)",service_config.share_name,service_config.directory);
    return ESP_OK;
}
esp_err_t reader_smb_stop(void)
{
    if(!service_running)return ESP_OK;
    server.stop_requested=1;
    TickType_t start=xTaskGetTickCount();
    // Both app control and the storage worker may wait for the same shutdown.
    while(service_running && xTaskGetTickCount()-start<pdMS_TO_TICKS(5000))vTaskDelay(pdMS_TO_TICKS(20));
    return service_running?ESP_ERR_TIMEOUT:ESP_OK;
}
