#include "../src/install/mbr_txn_journal.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;
static int fail_fsync_at;
static int fsync_calls;
extern int __real_fsync(int fd);
int __wrap_fsync(int fd) {
    fsync_calls++;
    if (fail_fsync_at && fsync_calls == fail_fsync_at) {
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}
#define CHECK(x) do { if (!(x)) { fprintf(stderr,"FAIL %s:%d: %s\n",__FILE__,__LINE__,#x); failures++; } } while (0)

static void fill_record(MjtJournalRecord *r) {
    memset(r,0,sizeof *r);
    MjtPolicy p={1,0,0,0};
    CHECK(mjt_init(&r->plan,&p)==MJT_OK);
    CHECK(mjt_apply(&r->plan,MJT_EV_PREFLIGHT_OK)==MJT_OK);
    CHECK(mjt_apply(&r->plan,MJT_EV_BACKUP_DURABLE)==MJT_OK);
    CHECK(mjt_apply(&r->plan,MJT_EV_JOURNAL_DURABLE)==MJT_OK);
    r->st_dev=11; r->st_ino=0; r->st_rdev=0x1234;
    r->disk_sectors=8192; r->logical_sector_size=512;
    memset(r->snapshot_sha256,'a',64); r->snapshot_sha256[64]=0;
    memset(r->transaction_id,'b',32); r->transaction_id[32]=0;
    strcpy(r->backup_name,"grub.backup");
    r->root_part=2; r->root_major=8; r->root_minor=2;
    memset(r->backup_sha256,'c',64); r->backup_sha256[64]=0;
    r->grub_write_set_bytes=58880;
    memset(r->grub_manifest_sha256,'d',64); r->grub_manifest_sha256[64]=0;
}
int main(void) {
    char tmp[]="/tmp/lordos-mbr-journal-XXXXXX";
    char *dir=mkdtemp(tmp);
    CHECK(dir!=NULL);
    if(!dir) return 1;
    int dfd=open(dir,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    CHECK(dfd>=0);
    if(dfd<0) return 1;

    char insecure_path[256];
    snprintf(insecure_path,sizeof insecure_path,"%s/insecure",dir);
    CHECK(mkdir(insecure_path,0700)==0);
    CHECK(chmod(insecure_path,0777)==0);
    int insecure_fd=open(insecure_path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    CHECK(insecure_fd>=0);
    if(insecure_fd>=0) {
        MjtJournalLock rejected={-1,0,0,0,0,"",0};
        CHECK(mjtj_lock_at(insecure_fd,"should-not-lock",&rejected)==MJTJ_INVALID);
        close(insecure_fd);
    }
    CHECK(chmod(insecure_path,0700)==0);
    CHECK(rmdir(insecure_path)==0);

    /* Reads are also restricted to trusted storage; never accept a journal
     * from a shared directory merely because its record checksum is valid. */
    CHECK(mkdir(insecure_path,0700)==0);
    int shared_fd=open(insecure_path,O_RDONLY|O_DIRECTORY|O_CLOEXEC);
    CHECK(shared_fd>=0);
    if(shared_fd>=0) {
        CHECK(chmod(insecure_path,0777)==0);
        MjtJournalRecord ignored;
        CHECK(mjtj_read_at(shared_fd,"missing.txn",&ignored)==MJTJ_INVALID);
        close(shared_fd);
        CHECK(chmod(insecure_path,0700)==0);
    }
    CHECK(rmdir(insecure_path)==0);

    MjtJournalLock lock={-1,0,0,0,0,"",0}, contender={-1,0,0,0,0,"",0};
    char overlong_lock_name[80]; memset(overlong_lock_name,'x',sizeof overlong_lock_name);
    overlong_lock_name[sizeof overlong_lock_name-1]=0;
    CHECK(mjtj_lock_at(dfd,overlong_lock_name,&contender)==MJTJ_INVALID);
    CHECK(mjtj_lock_at(dfd,"install.txn.lock",&lock)==MJTJ_OK);
    CHECK(mjtj_lock_at(dfd,"install.txn.lock",&contender)==MJTJ_BUSY);
    /* A lock handle must remain bound to the exact inode originally locked.
     * Simulate a stale/closed descriptor being replaced by another private file. */
    int replacement=openat(dfd,"replacement.lock",O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    CHECK(replacement>=0);
    if(replacement>=0) {
        close(lock.fd);
        lock.fd=replacement;
        MjtJournalRecord rejected_record;
        fill_record(&rejected_record);
        CHECK(mjtj_write_at(dfd,&lock,"must-not-write.txn",&rejected_record,0)==MJTJ_INVALID);
        mjtj_unlock(&lock);
        CHECK(unlinkat(dfd,"replacement.lock",0)==0);
        CHECK(mjtj_lock_at(dfd,"install.txn.lock",&lock)==MJTJ_OK);
    }
    /* The pathname must still resolve to the exact inode whose flock is held.
     * Replacing the lock directory entry must invalidate the old handle. */
    CHECK(unlinkat(dfd,"install.txn.lock",0)==0);
    int path_replacement=openat(dfd,"install.txn.lock",O_RDWR|O_CREAT|O_EXCL|O_CLOEXEC,0600);
    CHECK(path_replacement>=0);
    if(path_replacement>=0) {
        MjtJournalRecord rejected_record;
        fill_record(&rejected_record);
        CHECK(mjtj_write_at(dfd,&lock,"replaced-lock.txn",&rejected_record,0)==MJTJ_INVALID);
        close(path_replacement);
        CHECK(unlinkat(dfd,"install.txn.lock",0)==0);
        mjtj_unlock(&lock);
        CHECK(mjtj_lock_at(dfd,"install.txn.lock",&lock)==MJTJ_OK);
    }
    MjtJournalRecord r, got;
    fill_record(&r);
    CHECK(r.plan.sequence==3);
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&r,0)==MJTJ_OK);
    CHECK(mjtj_read_at(dfd,"install.txn",&got)==MJTJ_OK);
    CHECK(got.plan.sequence==3 && got.plan.state==MJT_JOURNAL_DURABLE);
    CHECK(got.st_rdev==r.st_rdev && !strcmp(got.snapshot_sha256,r.snapshot_sha256));
    CHECK(got.root_part==2 && got.root_major==8 && got.root_minor==2);
    CHECK(!strcmp(got.backup_sha256,r.backup_sha256));
    CHECK(got.grub_write_set_bytes==58880);
    CHECK(!strcmp(got.grub_manifest_sha256,r.grub_manifest_sha256));
    /* A valid checksum is insufficient if journal permissions are weakened. */
    CHECK(fchmodat(dfd,"install.txn",0644,0)==0);
    CHECK(mjtj_read_at(dfd,"install.txn",&got)==MJTJ_CORRUPT);
    CHECK(fchmodat(dfd,"install.txn",0600,0)==0);
    CHECK(mjtj_read_at(dfd,"install.txn",&got)==MJTJ_OK);
    MjtJournalRecord bad_target=r;
    bad_target.root_part=0;
    CHECK(mjtj_write_at(dfd,&lock,"invalid-target.txn",&bad_target,0)==MJTJ_INVALID);
    bad_target=r; bad_target.root_major=0;
    CHECK(mjtj_write_at(dfd,&lock,"invalid-target.txn",&bad_target,0)==MJTJ_INVALID);
    bad_target=r; bad_target.grub_write_set_bytes=58881;
    CHECK(mjtj_write_at(dfd,&lock,"invalid-grub.txn",&bad_target,0)==MJTJ_INVALID);
    bad_target=r; bad_target.grub_manifest_sha256[0]='G';
    CHECK(mjtj_write_at(dfd,&lock,"invalid-grub.txn",&bad_target,0)==MJTJ_INVALID);
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&r,0)==MJTJ_EXISTS);

    CHECK(mjtj_apply_event_at(dfd,&lock,"install.txn",&r,MJT_EV_ROOT_FORMAT_BEGIN)==MJTJ_OK);
    CHECK(r.plan.sequence==4 && r.plan.root_format_started);
    CHECK(mjtj_read_at(dfd,"install.txn",&got)==MJTJ_OK);
    CHECK(got.plan.sequence==4 && got.plan.root_format_started);

    MjtJournalRecord stale=r;
    stale.plan.sequence=5;
    stale.st_rdev++;
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    stale=r;
    stale.plan.sequence=5;
    stale.root_part=3; /* a transaction cannot silently retarget another partition */
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    stale=r;
    stale.plan.sequence=5;
    stale.backup_sha256[0]='d'; /* backup artifact identity is immutable */
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    stale=r;
    stale.plan.sequence=5;
    stale.grub_write_set_bytes=59392; /* audited write range is immutable */
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    stale=r;
    stale.plan.sequence=5;
    stale.grub_manifest_sha256[0]='e'; /* GRUB provenance cannot change mid-transaction */
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    stale=r;
    stale.plan.sequence=5;
    stale.plan.state=MJT_COMMITTED; /* not reachable from FORMAT_ROOT_BEGIN */
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    stale=r;
    stale.plan.sequence=5;
    stale.plan.policy.format_home=1; stale.plan.policy.mount_home=1;
    stale.home_part=3; stale.home_major=8; stale.home_minor=3; /* policy and target are internally consistent but immutable */
    CHECK(mjtj_write_at(dfd,&lock,"install.txn",&stale,4)==MJTJ_STALE);
    CHECK(mjtj_read_at(dfd,"install.txn",&got)==MJTJ_OK && got.plan.sequence==4);

    CHECK(symlinkat("install.txn",dfd,"journal-link")==0);
    CHECK(mjtj_read_at(dfd,"journal-link",&got)==MJTJ_CORRUPT);
    CHECK(unlinkat(dfd,"journal-link",0)==0);

    int jf=openat(dfd,"install.txn",O_RDWR|O_CLOEXEC);
    CHECK(jf>=0);
    if(jf>=0) {
        unsigned char bad=0xff;
        CHECK(pwrite(jf,&bad,1,100)==1);
        close(jf);
    }
    CHECK(mjtj_read_at(dfd,"install.txn",&got)==MJTJ_CORRUPT);
    CHECK(unlinkat(dfd,"install.txn",0)==0);

    /* Failure syncing the temporary file: no final journal may appear. */
    fill_record(&r);
    fsync_calls=0; fail_fsync_at=1;
    CHECK(mjtj_write_at(dfd,&lock,"file-sync.txn",&r,0)==MJTJ_IO);
    fail_fsync_at=0;
    CHECK(faccessat(dfd,"file-sync.txn",F_OK,0)!=0);

    /* The event helper must not advance caller state when directory durability
     * is uncertain; callers therefore cannot mistake this for permission to run mkfs. */
    fill_record(&r);
    CHECK(mjtj_write_at(dfd,&lock,"event-uncertain.txn",&r,0)==MJTJ_OK);
    MjtJournalRecord before_event=r;
    fsync_calls=0; fail_fsync_at=2;
    CHECK(mjtj_apply_event_at(dfd,&lock,"event-uncertain.txn",&r,MJT_EV_ROOT_FORMAT_BEGIN)==MJTJ_UNCERTAIN);
    fail_fsync_at=0;
    CHECK(r.plan.sequence==before_event.plan.sequence &&
          r.plan.state==before_event.plan.state && !r.plan.root_format_started);
    CHECK(mjtj_read_at(dfd,"event-uncertain.txn",&got)==MJTJ_OK);
    CHECK(got.plan.sequence==4 && got.plan.root_format_started);
    unlinkat(dfd,"event-uncertain.txn",0);

    /* Persisting the recovery acknowledgement must be accepted by the journal's
     * transition validator, including the newest event enum value. */
    fill_record(&r);
    CHECK(mjtj_write_at(dfd,&lock,"recovery-event.txn",&r,0)==MJTJ_OK);
    CHECK(mjtj_apply_event_at(dfd,&lock,"recovery-event.txn",&r,MJT_EV_ROOT_FORMAT_BEGIN)==MJTJ_OK);
    CHECK(mjtj_apply_event_at(dfd,&lock,"recovery-event.txn",&r,MJT_EV_FAILURE)==MJTJ_OK);
    CHECK(mjtj_apply_event_at(dfd,&lock,"recovery-event.txn",&r,MJT_EV_FILESYSTEMS_INSPECTED)==MJTJ_OK);
    CHECK(r.plan.state==MJT_ABORTED);
    CHECK(mjtj_read_at(dfd,"recovery-event.txn",&got)==MJTJ_OK && got.plan.state==MJT_ABORTED);
    unlinkat(dfd,"recovery-event.txn",0);

    /* Failure syncing the containing directory is explicitly uncertain. The
     * operation being journaled must not run, even if the file is readable. */
    fill_record(&r); /* initial durable record must be sequence 3 */
    fsync_calls=0; fail_fsync_at=2;
    CHECK(mjtj_write_at(dfd,&lock,"dir-sync.txn",&r,0)==MJTJ_UNCERTAIN);
    fail_fsync_at=0;
    CHECK(mjtj_read_at(dfd,"dir-sync.txn",&got)==MJTJ_OK);
    CHECK(got.plan.sequence==3);

    unlinkat(dfd,"dir-sync.txn",0);
    mjtj_unlock(&lock);
    CHECK(mjtj_lock_at(dfd,"install.txn.lock",&contender)==MJTJ_OK);
    mjtj_unlock(&contender);
    unlinkat(dfd,"install.txn.lock",0);
    close(dfd);
    rmdir(dir);
    if(failures) { fprintf(stderr,"%d MBR journal test(s) failed\n",failures); return 1; }
    puts("MBR transaction journal tests passed");
    return 0;
}
