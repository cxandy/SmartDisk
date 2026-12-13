#include <errno.h>
#include <stddef.h>
#include <string.h>
#include <unistd.h>

/* ESP-IDF/newlib declares gethostname(), but does not implement it.
 * libsmb2 needs it for its server identity; this test AP has a fixed hostname. */
int gethostname(char *name,size_t len)
{
    static const char hostname[]="ESP32-SMB-TEST";
    if(!name || !len){errno=EINVAL;return -1;}
    if(len<sizeof(hostname)){memcpy(name,hostname,len);name[len-1]=0;errno=ENAMETOOLONG;return -1;}
    memcpy(name,hostname,sizeof(hostname));return 0;
}
