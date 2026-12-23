/* SPDX-License-Identifier: GPL-2.0-or-later
 * The runtime's own save code on a computer (saves.sh): "make" saves as a game would, "show" prints what a game would see of them,
 * "session" loads a save three times without a restart, with a return to the title menu after each. */
#ifndef __x86_64__
#define SOTC_ANDROID 1   /* as the app is built; otherwise runtime.h has x86 code */
#endif
#include "../app/src/main/cpp/runtime/runtime_savedata.c"

static const char *user_dir;
static char mounted[1024];
const char *runtime_file_user_dir(void) { return user_dir; }
int runtime_file_mount(const char *guest, const char *host) { (void)guest; snprintf(mounted,sizeof(mounted),"%s",host); return 0; }
void runtime_file_unmount(const char *guest) { (void)guest; }
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid) { (void)table; (void)count; (void)nid; return 0; }

#define CHECK(x) do { if (!(x)) { fprintf(stderr,"saves_runtime: line %d: %s\n",__LINE__,#x); exit(1); } } while (0)

static void save(const char *name, uint32_t number) {
    DirName dir={{0}}; snprintf(dir.data,sizeof(dir.data),"%s",name);
    Mount2 m={.user=1,.dir=&dir,.blocks=200+number,.mode=MODE_CREATE2};
    MountResult r;
    CHECK(!save_mount2(&m,&r));
    char path[1100]; snprintf(path,sizeof(path),"%s/data.bin",mounted);
    FILE *f=fopen(path,"wb");
    CHECK(f);
    for (uint32_t i=0;i<50000;++i) { const uint32_t v=i*2654435761u+number; fwrite(&v,4,1,f); }
    CHECK(!fclose(f));
    Param p={.user_param=number};
    snprintf(p.title,sizeof(p.title),"Title %u",number);
    snprintf(p.detail,sizeof(p.detail),"Detail %u",number);
    CHECK(!save_set_param(&r.point,0,&p,sizeof(p)));
    const Icon icon={.buffer="picture",.buffer_size=7,.data_size=7};
    CHECK(!save_icon(&r.point,&icon));
    CHECK(!save_umount_backup(&r.point));
}

static uint32_t sum(const char *path) {
    FILE *f=fopen(path,"rb");
    uint32_t h=2166136261u; int c;
    if (!f) return 0;
    while ((c=fgetc(f))!=EOF) h=(h^(uint32_t)c)*16777619u;
    fclose(f);
    return h;
}

/* One save, opened and closed the way a game does it: read (mode 1) or written over (mode 2). */
static void visit(const char *name, uint32_t mode, uint32_t *number) {
    DirName dir={{0}}; snprintf(dir.data,sizeof(dir.data),"%s",name);
    Mount2 m={.user=1,.dir=&dir,.blocks=96,.mode=mode};
    MountResult r;
    CHECK(!save_mount2(&m,&r));
    CHECK(!strcmp(r.point.data,"/savedata0"));   /* nothing else is still open */
    uint64_t info[6];
    CHECK(!save_mount_info(&r.point,info) && info[0]==96 && info[1]>=95);   /* 96 before the first write */
    char path[1100]; snprintf(path,sizeof(path),"%s/data.bin",mounted);
    FILE *f=fopen(path,mode==MODE_RDONLY ? "rb" : "wb");
    CHECK(f);
    if (mode==MODE_RDONLY) CHECK(fread(number,sizeof(*number),1,f)==1);
    else CHECK(fwrite(number,sizeof(*number),1,f)==1);
    CHECK(!fclose(f));
    if (mode!=MODE_RDONLY) {
        Param p={.user_param=*number};
        CHECK(!save_set_param(&r.point,0,&p,sizeof(p)));
    }
    CHECK(!save_umount_backup(&r.point));
    CHECK(!runtime_savedata_mounted());
    if (mode!=MODE_RDONLY) {
        const CheckBackup check={.user=1,.dir=&dir};
        CHECK(!save_check_backup(&check));
    }
}
/* What a title menu needs to offer "Continue": both saves, each with its own number. */
static void both_listed(uint32_t profile, uint32_t progress) {
    DirName names[4]; Param params[4]; SearchInfo infos[4];
    SearchCond cond={.user=1,.key=3,.order=1};
    SearchResult result={.names=names,.names_capacity=4,.params=params,.infos=infos};
    CHECK(!save_search(&cond,&result));
    CHECK(result.hits==2 && result.set_count==2);
    int seen=0;
    for (int i=0;i<2;++i) {
        if (!strcmp(names[i].data,"PROFILE")) { CHECK(params[i].user_param==profile); seen|=1; }
        if (!strcmp(names[i].data,"PROGRESS")) { CHECK(params[i].user_param==progress); seen|=2; }
        CHECK(infos[i].blocks==96 && infos[i].free_blocks==95);
    }
    CHECK(seen==3);
}
/* The order of the calls is the one a game made on a device: start, "Continue", "Quit Game", "Continue" and so on, in one process. */
static void session(void) {
    uint32_t profile=100, progress=200, read=0;
    const char *const names[]={"PROFILE","PROGRESS"};
    for (int i=0;i<2;++i) {
        DirName dir={{0}}; snprintf(dir.data,sizeof(dir.data),"%s",names[i]);
        Mount2 m={.user=1,.dir=&dir,.blocks=96,.mode=MODE_CREATE2};
        MountResult r;
        CHECK(!save_mount2(&m,&r) && !save_umount_backup(&r.point));
        visit(names[i],2,i ? &progress : &profile);
    }
    for (int i=0;i<3;++i) both_listed(profile,progress);
    visit("PROFILE",MODE_RDONLY,&read); CHECK(read==profile);
    for (int load=1;load<=3;++load) {
        visit("PROGRESS",MODE_RDONLY,&read); CHECK(read==progress);
        ++profile; visit("PROFILE",2,&profile);
        ++profile; visit("PROFILE",2,&profile);     /* Quit Game writes both */
        ++progress; visit("PROGRESS",2,&progress);
        both_listed(profile,progress);
    }
    printf("three loads in one session\n");
}

int main(int argc, char **argv) {
    if (argc!=4) return 2;
    user_dir=argv[2];
    runtime_savedata_configure(argv[3]);
    CHECK(!save_initialize(NULL));
    if (!strcmp(argv[1],"make")) {
        /* The newest has neither the first nor the last name: only its time says that it is the newest. */
        save("SAVE00",1); save("SAVE02",2); sleep(2); save("SAVE01",3);
        char text[16]="memory";
        CHECK(!memory_setup(1,4096,NULL) && !memory_set(1,text,sizeof(text),100));
        return 0;
    }
    if (!strcmp(argv[1],"session")) { session(); return 0; }
    DirName names[16]; Param params[16]; SearchInfo infos[16];
    SearchCond cond={.user=1,.key=3,.order=1};
    SearchResult result={.names=names,.names_capacity=16,.params=params,.infos=infos};
    CHECK(!save_search(&cond,&result));
    printf("%u saves, the newest first\n",result.hits);
    for (uint32_t i=0;i<result.set_count;++i) {
        Mount2 m={.user=1,.dir=&names[i],.mode=MODE_RDONLY};
        MountResult r;
        CHECK(!save_mount2(&m,&r));
        char data[1100], icon[1100]; snprintf(data,sizeof(data),"%s/data.bin",mounted);
        CHECK(!runtime_savedata_icon(1,names[i].data,icon,sizeof(icon)));
        const uint32_t data_sum=sum(data), icon_sum=sum(icon);
        CHECK(!save_umount(&r.point));
        const CheckBackup check={.user=1,.dir=&names[i]};
        const char *backup=save_check_backup(&check) ? "none" : "there";
        printf("%s: %s, %s, %u, time %lld, blocks %llu, free %llu, data %08x, icon %08x, backup %s\n",names[i].data,params[i].title,params[i].detail,params[i].user_param,
               (long long)params[i].mtime,(unsigned long long)infos[i].blocks,(unsigned long long)infos[i].free_blocks,data_sum,icon_sum,backup);
    }
    char text[16]="";
    if (result.hits) CHECK(!memory_setup(1,4096,NULL) && !memory_get(1,text,sizeof(text),100));
    printf("memory: %s\n",text);
    return 0;
}
