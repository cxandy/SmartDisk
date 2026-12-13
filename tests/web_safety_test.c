#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../main/web_path.h"

static void path_tests(void)
{
    const char *allowed[] = {"/", "/photo.jpg", "/one/two/三四.txt", "/数据/2026 年记录.txt", "/literal%2e%2e.txt", "/100% complete", "/😀.txt"};
    const char *rejected[] = {"", "relative", "/../secret", "/one/../../secret", "/./file", "//name", "/name/", "/C:/file", "/one\\two", "/bad?name", "/bad*name", "/bad\"name", "/bad|name", "/trailing.", "/space ", "/bad\nname", "/\xc0\xaf", "/\xed\xa0\x80", "/\xf4\x90\x80\x80", "/\xe6\x96"};
    for (size_t i=0;i<sizeof(allowed)/sizeof(allowed[0]);++i) assert(web_valid_path(allowed[i], 512));
    for (size_t i=0;i<sizeof(rejected)/sizeof(rejected[0]);++i) assert(!web_valid_path(rejected[i], 512));
    char decoded[512];
    assert(web_url_decode("%2F%E6%95%B0%E6%8D%AE%2Fnote+1.txt", decoded, sizeof(decoded)));
    assert(strcmp(decoded, "/数据/note 1.txt")==0 && web_valid_path(decoded,512));
    assert(web_url_decode("/%2e%2e/private",decoded,sizeof(decoded)) && !web_valid_path(decoded,512));
    assert(web_url_decode("/%5c..%5cprivate",decoded,sizeof(decoded)) && !web_valid_path(decoded,512));
    assert(!web_url_decode("/abc%00suffix",decoded,sizeof(decoded)));
    assert(!web_url_decode("/abc%",decoded,sizeof(decoded)));
    assert(!web_url_decode("/abc%0",decoded,sizeof(decoded)));
    assert(!web_url_decode("/abc%XX",decoded,sizeof(decoded)));
    assert(!web_url_decode("/abc",decoded,3));
    assert(web_url_decode("/%252e%252e",decoded,sizeof(decoded)) && web_valid_path(decoded,512));
    char long_name[1024];
    long_name[0]='/'; memset(long_name+1,'a',255);long_name[256]=0;
    assert(web_valid_path(long_name,512));
    long_name[256]='a';long_name[257]=0;assert(!web_valid_path(long_name,512));
    long_name[0]='/';
    for(size_t i=0;i<100;++i) memcpy(long_name+1+3*i,"中",3);
    long_name[301]=0;assert(web_valid_path(long_name,512));
    assert(!web_valid_path(long_name,301));
    for(size_t i=0;i<127;++i) memcpy(long_name+1+4*i,"😀",4);
    long_name[509]=0;assert(web_valid_path(long_name,1024));
    memcpy(long_name+509,"😀",4);long_name[513]=0;assert(!web_valid_path(long_name,1024));
}

static void image_tests(void)
{
    const char *project="wireless_tf_reader";
    unsigned char image[288]={0};
    image[0]=0xe9;image[1]=4;image[12]=9;
    image[32]=0x32;image[33]=0x54;image[34]=0xcd;image[35]=0xab;
    memcpy(image+80,project,strlen(project)+1);
    assert(web_valid_image_prefix(image,sizeof(image),project));
    assert(!web_valid_image_prefix(image,287,project));
    image[12]=5;assert(!web_valid_image_prefix(image,sizeof(image),project));image[12]=9;
    image[0]=0;assert(!web_valid_image_prefix(image,sizeof(image),project));image[0]=0xe9;
    image[1]=0;assert(!web_valid_image_prefix(image,sizeof(image),project));image[1]=17;
    assert(!web_valid_image_prefix(image,sizeof(image),project));image[1]=4;
    image[32]=0;assert(!web_valid_image_prefix(image,sizeof(image),project));image[32]=0x32;
    image[80]='x';assert(!web_valid_image_prefix(image,sizeof(image),project));image[80]='w';
    image[80+strlen(project)]='x';assert(!web_valid_image_prefix(image,sizeof(image),project));
    assert(web_valid_upload_length(0));
    assert(web_valid_upload_length(UINT32_MAX));
    assert(!web_valid_upload_length((uint64_t)UINT32_MAX+1));
}

int main(void)
{
    path_tests();image_tests();
    puts("Web safety: Unicode/FAT paths, traversal/NUL, upload bounds, OTA identity: PASS");
    return 0;
}
