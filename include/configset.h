#ifndef __CONFIGSET_H
#define __CONFIGSET_H

// One parsed config file: an ordered key/value list plus where it came from and how to write it back.
// C++ only -- C translation units see an opaque `config_set_t` (see config.h). Storage and key rules live
// here; file syntax (legacy / libconfig) stays in config.cpp, which drives a set through this interface.

#include <stddef.h>
#include <string.h>

#include "config.h" // CONFIG_KEY_*_LEN

struct config_value_t
{
    // Including the NULL terminator
    char key[CONFIG_KEY_NAME_LEN];
    char val[CONFIG_KEY_VALUE_LEN];

    struct config_value_t *next;
};

class ConfigSet
{
public:
    // Registry slots are static storage; a zeroed set is "unused" (type 0).
    constexpr ConfigSet() = default;
    ConfigSet(const ConfigSet &) = delete;
    ConfigSet &operator=(const ConfigSet &) = delete;

    // (Re)initialise in place. fileName is copied; false on OOM (set left empty, unnamed).
    bool init(int type, const char *fileName, u32 uid);
    // Drop all entries and the file name. The set itself stays usable (registry slots).
    void release();

    // Heap sets: malloc + placement new (no exceptions/nothrow machinery). NULL on OOM.
    static ConfigSet *create(int type, const char *fileName, u32 uid);
    static void destroy(ConfigSet *set);
    ConfigSet *clone(u32 uid) const;

    int type() const { return type_; }
    u32 uid() const { return uid_; }
    void refreshUid(); // invalidate cached presentation values after a live runtime update
    const char *filename() const { return filename_; }
    // openFile()/openFileBuffer() resolve an "mc?" placeholder in place, so they need the real buffer.
    char *filenameForOpen() { return filename_; }
    bool rename(const char *fileName);
    bool modified() const { return modified_ != 0; }
    bool readMissing() const { return readMissing_; }
    void setReadMissing(bool missing) { readMissing_ = missing; }
    void markModified() { modified_ = 1; }
    void clearModified() { modified_ = 0; }
    // Direct, successfully read game CFGs may be removed when no serialized keys remain.
    // Do not enable this for global configs or overrides with an alternate read source.
    void allowEmptyFileRemoval() { removeEmptyFile_ = true; }
    // A direct game CFG that was absent when read: a successful write makes it ours, so a later
    // "remove settings" in the same game menu may unlink it instead of leaving a 0-byte file.
    void allowEmptyFileRemovalAfterWrite() { removeEmptyFileAfterWrite_ = true; }
    bool emptyFileRemovalAllowed() const { return removeEmptyFile_; }
    void wroteFile()
    {
        if (removeEmptyFileAfterWrite_)
            removeEmptyFile_ = true;
    }
    bool hasPersistentEntries() const;
    // CFG_FMT_*: latched from the file we READ, honoured on write.
    int format() const { return format_; }
    void setFormat(int fmt) { format_ = fmt; }
    const config_value_t *entries() const { return head_; }
    config_value_t *entries() { return head_; }

    // Keys beginning with '#' are runtime-only and never mark the set modified.
    int setStr(const char *key, const char *value);
    int getStr(const char *key, const char **value) const;
    // Clears `value` when the key is absent.
    int getStrCopy(const char *key, char *value, int length) const;
    int setInt(const char *key, int value);
    int getInt(const char *key, int *value) const;
    int setColor(const char *key, const unsigned char *color);
    int getColor(const char *key, unsigned char *color) const;
    int removeKey(const char *key);
    void merge(const ConfigSet &source);
    void getDiscIDBinary(void *dst) const; // dst has to have 5 bytes space

    // Low level append: no uniqueness check, no validation, never marks modified.
    bool append(const char *key, const char *val);
    // Empty the list and mark modified.
    void clear();

    // VMC slot helpers (key names are file format, see CONFIG_ITEM_VMC*).
    // once: slot 2 comes back empty when it has the same card as slot 1.
    void getVMC(char *vmc, int length, int slot, bool once) const;
    void setVMC(const char *vmc, int slot);
    void removeVMC(int slot);
    void getVMCDisable(int slot, int *disabled) const;
    void setVMCDisable(int slot, int disabled);
    void removeVMCDisable(int slot);

private:
    config_value_t *find(const char *name) const;
    void freeEntries();
    void indexAdd(config_value_t *it);
    void indexRebuild(unsigned int size);
    static config_value_t *indexFind(const struct config_index_t *index, const char *name);
    void indexRemove(const char *key);
    void dropIndex();

    int type_ = 0;
    config_value_t *head_ = NULL;
    config_value_t *tail_ = NULL;
    struct config_index_t *index_ = NULL;        // key hash index for large sets; NULL: find walks the list
    struct config_index_t *indexRetired_ = NULL; // the table index_ replaced, freed at the next rebuild
    unsigned int indexUsed_ = 0;                 // slots filled in index_, removed ones included
    unsigned int count_ = 0;
    char *filename_ = NULL;
    int modified_ = 0;
    bool readMissing_ = false; // only a confirmed missing-file result, never a failed read
    bool removeEmptyFile_ = false;
    bool removeEmptyFileAfterWrite_ = false;
    int format_ = 0;
    u32 uid_ = 0;
};

#endif
