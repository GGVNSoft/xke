#include "DNS.H"
#include "NET.H"
#include "STRING.H"
#include "PRINTF.H"
#include "PIT.H"

static u32 dns_server;
static u32 last_result;
static int got_reply;

void dns_init(void){ dns_server=NET_IP(10,0,2,3); got_reply=0; last_result=0; }
void dns_set_server(u32 ip){dns_server=ip;}
u32 dns_get_server(void){return dns_server;}
static u16 rd16(const u8*p){return ((u16)p[0]<<8)|p[1];}
static int dns_skip_name(const u8*pkt,u32 len,u32 offset){u32 p=offset;while(p<len){u8 l=pkt[p];if(l==0)return(int)(p-offset)+1;if((l&0xC0)==0xC0)return(int)(p-offset)+2;p+=1+l;}return -1;}
static int dns_encode_name(const char*host,u8*out,u32 max){u32 p=0;const char*s=host;if(!host||!host[0])return-1;while(*s){const char*dot=s;while(*dot&&*dot!='.')dot++;int label=(int)(dot-s);if(label==0||label>63)return-1;if(p+1+(u32)label>=max)return-1;out[p++]=(u8)label;for(int i=0;i<label;i++)out[p++]=(u8)s[i];s=(*dot=='.')?dot+1:dot;}if(p>=max)return-1;out[p++]=0;return(int)p;}
static void dns_reply(u32 src_ip,u16 src_port,const u8*data,u32 len){(void)src_ip;(void)src_port;if(!data||len<12)return;u16 flags=rd16(data+2);if(!(flags&0x8000))return;if((flags&15)!=0)return;u16 qd=rd16(data+4);u16 an=rd16(data+6);if(!an)return;u32 p=12;for(int i=0;i<qd;i++){int n=dns_skip_name(data,len,p);if(n<0)return;p+=(u32)n+4;}for(int i=0;i<an;i++){int n=dns_skip_name(data,len,p);if(n<0)return;p+=(u32)n;if(p+10>len)return;u16 type=rd16(data+p);u16 rdlen=rd16(data+p+8);p+=10;if(p+rdlen>len)return;if(type==1&&rdlen==4){last_result=((u32)data[p]<<24)|((u32)data[p+1]<<16)|((u32)data[p+2]<<8)|data[p+3];got_reply=1;return;}p+=rdlen;}}

int dns_resolve(const char*hostname,u32*out_ip,u32 timeout_ticks){
    if(!net_present()||!hostname||!out_ip)return -1;
    u32 server=dns_server?dns_server:(net_gateway()+1);
    static u8 query[512]; memset(query,0,sizeof(query)); query[0]=0xAB;query[1]=0xCD;query[2]=1;query[4]=0;query[5]=1;
    int name_len=dns_encode_name(hostname,query+12,sizeof(query)-12);if(name_len<0)return -2;
    u32 p=12+(u32)name_len;query[p++]=0;query[p++]=1;query[p++]=0;query[p++]=1;
    got_reply=0;last_result=0;udp_bind(5353,dns_reply);
    u8 mac[6];
    if(arp_lookup(server,mac)!=0) arp_request(server);
    int sent=0;
    for(int attempt=0;attempt<4 && !sent;attempt++){
        if(arp_lookup(server,mac)!=0){
            arp_request(server);
            u32 arp_start=(u32)pit_ticks();
            while((u32)pit_ticks()-arp_start<250){net_poll();if(got_reply)break;if(arp_lookup(server,mac)==0)break;}
        }
        if(arp_lookup(server,mac)==0 && udp_send(server,5353,53,query,p)==0){sent=1;break;}
        u32 retry_start=(u32)pit_ticks();while((u32)pit_ticks()-retry_start<100){net_poll();if(got_reply)break;}
    }
    if(!sent && !got_reply){udp_unbind(5353);return -3;}
    u32 start=(u32)pit_ticks();while((u32)pit_ticks()-start<timeout_ticks){net_poll();if(got_reply)break;}udp_unbind(5353);if(!got_reply)return -4;*out_ip=last_result;return 0;
}
