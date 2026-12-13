/* Freestanding TLS client. Only the browser worker calls this module. */
#include "socket.h"
#include "bearssl.h"

static br_ssl_client_context client;
static br_x509_minimal_context verifier;
static br_x509_trust_anchor anchors[8];
static br_x509_decoder_context decoders[8];
static unsigned char names[8][512],der[16384],records[BR_SSL_BUFSIZE_BIDI];
static int socket_fd;
static volatile int *stop;
static u32 started;

int memcmp(const void *a,const void *b,size_t n) {
  const u8 *x=a,*y=b;
  while (n--) { if (*x!=*y) return *x-*y; x++;y++; }
  return 0;
}
void *memmove(void *dest,const void *src,size_t n) {
  u8 *d=dest;
  const u8 *s=src;
  if ((u32)d<=(u32)s) return memcpy(d,s,n);
  while (n) { n--; d[n]=s[n]; }
  return dest;
}
static void dn(void *ctx,const void *buf,size_t n) {
  br_x500_name *name=ctx;
  if (name->len>512 || n>512-name->len) {name->len=513;return;}
  memcpy(name->data+name->len,buf,n);
  name->len+=n;
}
static int load_roots(void) {
  int n=Read("/boot/tlsroots.bin",der,sizeof(der)),at=0,num=0;
  while (at<n) {
    if (n-at<2 || num==8) return 0;
    int len=der[at]+256*der[at+1];
    at+=2;
    if (!len || n-at<len) return 0;
    br_x509_trust_anchor *a=&anchors[num];
    a->dn.data=names[num];
    a->dn.len=0;
    br_x509_decoder_context *d=&decoders[num++];
    br_x509_decoder_init(d,dn,&a->dn);
    br_x509_decoder_push(d,der+at,len);
    br_x509_pkey *p=br_x509_decoder_get_pkey(d);
    if (!p || !br_x509_decoder_isCA(d) || !a->dn.len || a->dn.len>512) return 0;
    a->pkey=*p;
    a->flags=BR_X509_TA_CA;
    at+=len;
  }
  return num;
}
static int set_clock(void) {
  CalendarTime t;
  if (Calendar(&t)<0 || t.year<2025 || t.year>2099 || !t.month || t.month>12 ||
      !t.day || t.day>31 || t.hour>23 || t.minute>59 || t.second>59) return 0;
  static const int offsets[]={0,31,59,90,120,151,181,212,243,273,304,334};
  u32 days=719528+365*(t.year-1970)+(t.year-1969)/4+offsets[t.month-1]+t.day-1;
  if (t.month>2 && !(t.year%4)) days++;
  br_x509_minimal_set_time(&verifier,days,3600*t.hour+60*t.minute+t.second);
  return 1;
}
static int transfer(int writing,void *buf,size_t n) {
  if (n>NET_MSS) n=NET_MSS;
  u32 last=Tick();
  while (!*stop && Tick()-started<3000 && Tick()-last<700) {
    int r=writing?send(socket_fd,buf,n):recv(socket_fd,buf,n);
    if (r!=S_AGAIN) return r>0?r:-1;
    Yield(1);
  }
  return -1;
}
static int pull(void *ctx,unsigned char *data,size_t n) {
  (void)ctx;return transfer(0,data,n);
}
static int push(void *ctx,const unsigned char *data,size_t n) {
  (void)ctx;return transfer(1,(void*)data,n);
}
int tls_get(int fd,const char *host,const char *request,char *out,int cap,volatile int *cancel) {
  static const uint16_t suites[]={
    BR_TLS_ECDHE_RSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_CHACHA20_POLY1305_SHA256,
    BR_TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256,
    BR_TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256
  };
  int roots=load_roots();
  if (!roots) {Log("TLS trust store invalid\n");return S_INVALID;}
  br_ssl_client_zero(&client);
  br_ssl_engine_context *e=&client.eng;
  br_ssl_engine_set_versions(e,BR_TLS12,BR_TLS12);
  br_ssl_engine_set_suites(e,suites,sizeof(suites)/sizeof(suites[0]));
  br_x509_minimal_init(&verifier,&br_sha256_vtable,anchors,roots);
  if (!set_clock()) {Log("TLS clock invalid\n");return S_INVALID;}
  br_ssl_engine_set_rsavrfy(e,br_rsa_i31_pkcs1_vrfy);
  br_ssl_engine_set_default_ecdsa(e);
  br_x509_minimal_set_rsa(&verifier,br_rsa_i31_pkcs1_vrfy);
  br_x509_minimal_set_ecdsa(&verifier,br_ssl_engine_get_ec(e),br_ssl_engine_get_ecdsa(e));
  const br_hash_class *hashes[]={&br_sha256_vtable,&br_sha384_vtable,&br_sha512_vtable};
  for (int i=0;i<3;i++) {
    br_ssl_engine_set_hash(e,br_sha256_ID+i,hashes[i]);
    br_x509_minimal_set_hash(&verifier,br_sha256_ID+i,hashes[i]);
  }
  br_ssl_engine_set_x509(e,&verifier.vtable);
  br_ssl_engine_set_prf_sha256(e,br_tls12_sha256_prf);
  br_ssl_engine_set_default_aes_gcm(e);
  br_ssl_engine_set_default_chapol(e);
  br_ssl_engine_set_buffer(e,records,sizeof(records),1);
  socket_fd=fd;stop=cancel;started=Tick();
  br_sslio_context io;
  if (br_ssl_client_reset(&client,host,0)) {
    br_sslio_init(&io,e,pull,0,push,0);
    if (!br_sslio_write_all(&io,request,strlen(request)) && !br_sslio_flush(&io)) {
      int used=0;
      while (used<cap && !*stop) {
        int n=br_sslio_read(&io,out+used,cap-used);
        if (n<0) break;
        used+=n;
      }
      if (used && !*stop && !br_ssl_engine_last_error(e) && (used==cap || e->shutdown_recv)) {
        Log("TLS verified\n");
        return used;
      }
    }
  }
  int code=br_ssl_engine_last_error(e);
  char log[40]="TLS error ";
  number(code,log+10);
  Log(log);Log("\n");
  return code==BR_ERR_NO_RANDOM?S_AGAIN:code>=32 && code<80?S_DENIED:S_IO;
}
