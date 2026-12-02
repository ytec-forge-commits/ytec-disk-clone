#include "ytec/bootrepair/bcdboot.h"
#include <Windows.h>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
namespace {
void check(bool ok,const char* message){if(!ok){throw std::runtime_error(message);}}
struct OwnedTemporaryDirectory {
  static std::filesystem::path temporary_parent(){
    auto path=std::filesystem::absolute(std::filesystem::temp_directory_path()).lexically_normal();
    if(path.filename().empty()){path=path.parent_path();}return path;
  }
  static unsigned int sequence(){static std::atomic<unsigned int> next{};return next.fetch_add(1U);}
  std::filesystem::path parent=temporary_parent();
  std::wstring name=L"ytec-bcd-rename-"+std::to_wstring(GetCurrentProcessId())+L"-"+std::to_wstring(GetTickCount64())+L"-"+std::to_wstring(sequence());
  std::filesystem::path root=parent/name;
  bool created{};
  OwnedTemporaryDirectory(){created=std::filesystem::create_directory(root);check(created,"fresh owned native rename directory");}
  ~OwnedTemporaryDirectory(){
    const auto resolved=std::filesystem::absolute(root).lexically_normal();
    if(created && resolved.parent_path()==parent && resolved.filename()==name && !std::filesystem::is_symlink(resolved)){
      std::error_code ignored;std::filesystem::remove_all(resolved,ignored);
    }
  }
};
void write_owned(const std::filesystem::path& path,const std::string& value){std::ofstream stream(path,std::ios::binary);stream<<value;stream.close();check(stream.good(),"write synthetic file only");}
std::string read_owned(const std::filesystem::path& path){std::ifstream stream(path,std::ios::binary);return {(std::istreambuf_iterator<char>(stream)),std::istreambuf_iterator<char>()};}
void native_rename_preserves_identity_for_backup_and_short_store_names(){
  OwnedTemporaryDirectory owned;auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto original=owned.root/L"source";const auto backup=owned.root/L"BCD.owned-backup-long-name";const auto final=owned.root/L"BCD";
  write_owned(original,"synthetic original store");
  const auto before=fs->observe_regular_file_identity(original.wstring());check(before && before.value(),"native source identity");
  auto moved=fs->move_file_no_replace(original.wstring(),backup.wstring(),*before.value());
  if(!moved){std::cerr<<"native backup rename code="<<moved.error().native_code<<'\n';}
  check(moved.has_value(),"native long backup rename must succeed");
  const auto retained=fs->observe_regular_file_identity(backup.wstring());
  check(retained && retained.value() && retained.value()->file_id==before.value()->file_id && !std::filesystem::exists(original),"same opened file identity moved to backup");
  auto restored=fs->move_file_no_replace(backup.wstring(),final.wstring(),*retained.value());
  if(!restored){std::cerr<<"native short rename code="<<restored.error().native_code<<'\n';}
  check(restored.has_value(),"native short BCD name must succeed during restore/publication");
  const auto after=fs->observe_regular_file_identity(final.wstring());
  check(after && after.value() && after.value()->file_id==before.value()->file_id && !std::filesystem::exists(backup) && read_owned(final)=="synthetic original store","identity and complete bytes preserved across both native renames");
}
void native_rename_rejects_existing_destination_and_stale_source(){
  OwnedTemporaryDirectory owned;auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto source=owned.root/L"source";const auto destination=owned.root/L"BCD";
  write_owned(source,"source bytes");write_owned(destination,"foreign destination");
  const auto observed=fs->observe_regular_file_identity(source.wstring());check(observed && observed.value(),"native source observed");
  check(!fs->move_file_no_replace(source.wstring(),destination.wstring(),*observed.value()) &&
      read_owned(source)=="source bytes" && read_owned(destination)=="foreign destination","native no-replace must keep both files unchanged");
  std::filesystem::remove(destination);write_owned(source,"changed source bytes and length");
  check(!fs->move_file_no_replace(source.wstring(),destination.wstring(),*observed.value()) &&
      read_owned(source)=="changed source bytes and length" && !std::filesystem::exists(destination),"native identity drift must stop before rename");
}
void native_rename_uses_the_verified_destination_directory(){
  OwnedTemporaryDirectory owned;auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto from=owned.root/L"from";const auto to=owned.root/L"to";
  check(std::filesystem::create_directory(from) && std::filesystem::create_directory(to),"owned separate parents");
  const auto source=from/L"source";const auto destination=to/L"BCD";
  write_owned(source,"relative parent binding");
  const auto observed=fs->observe_regular_file_identity(source.wstring());check(observed && observed.value(),"native cross-parent source identity");
  const auto moved=fs->move_file_no_replace(source.wstring(),destination.wstring(),*observed.value());
  check(moved && read_owned(destination)=="relative parent binding" && !std::filesystem::exists(source) &&
      !std::filesystem::exists(from/L"BCD"),"native rename must resolve the short name against the verified destination handle");
}
void native_owned_cleanup_accepts_the_current_post_rename_identity(){
  OwnedTemporaryDirectory owned;auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto original=owned.root/L"source";const auto backup=owned.root/L"BCD.owned-backup";
  write_owned(original,"owned cleanup bytes");
  const auto before=fs->observe_regular_file_identity(original.wstring());check(before && before.value(),"owned cleanup source identity");
  check(fs->move_file_no_replace(original.wstring(),backup.wstring(),*before.value()).has_value(),"owned cleanup backup rename");
  const auto moved=fs->observe_regular_file_identity(backup.wstring());check(moved && moved.value(),"post-rename deletion identity");
  const auto removed=fs->remove_file_if_identity_matches(backup.wstring(),*moved.value());
  if(!removed){std::cerr<<"native owned cleanup code="<<removed.error().native_code<<'\n';}
  check(removed && !std::filesystem::exists(backup),"only the exact current post-rename file may be removed");
}
void native_identity_rejection_explains_drift_without_disclosing_the_path(){
  OwnedTemporaryDirectory owned;auto fs=ytec::bootrepair::make_windows_bcd_store_file_system();
  const auto backup=owned.root/L"BCD.ytec-rebuild-backup";
  write_owned(backup,"retained synthetic prior store");
  const auto observed=fs->observe_regular_file_identity(backup.wstring());check(observed && observed.value(),"diagnostic prior store identity");
  auto stale=*observed.value();++stale.change_time;
  const auto rejected=fs->remove_file_if_identity_matches(backup.wstring(),stale);
  check(!rejected && std::filesystem::exists(backup) && read_owned(backup)=="retained synthetic prior store","identity diagnostics must never permit deletion");
  const auto& message=rejected.error().message;
  check(message.find(L"role=backup")!=std::wstring::npos &&
      message.find(L"volume_same=1")!=std::wstring::npos && message.find(L"file_id_same=1")!=std::wstring::npos &&
      message.find(L"length_same=1")!=std::wstring::npos && message.find(L"last_write_same=1")!=std::wstring::npos &&
      message.find(L"change_same=0")!=std::wstring::npos && message.find(owned.root.wstring())==std::wstring::npos,
      "native rejection must identify only the changed field and backup role without an absolute path");
  const auto destination=owned.root/L"BCD";
  const auto move=fs->move_file_no_replace(backup.wstring(),destination.wstring(),stale);
  check(!move && move.error().message.find(L"role=backup")!=std::wstring::npos &&
      move.error().message.find(L"change_same=0")!=std::wstring::npos && !std::filesystem::exists(destination),
      "stale backup restoration must keep the original protection and explain its changed field");
  write_owned(destination,"fresh synthetic replacement");
  const auto replacement=fs->observe_regular_file_identity(destination.wstring());check(replacement && replacement.value(),"diagnostic new store identity");
  auto incorrect_length=*replacement.value();++incorrect_length.length;
  const auto removed=fs->remove_file_if_identity_matches(destination.wstring(),incorrect_length);
  check(!removed && std::filesystem::exists(destination) && removed.error().message.find(L"role=store")!=std::wstring::npos &&
      removed.error().message.find(L"length_same=0")!=std::wstring::npos && removed.error().message.find(L"change_same=1")!=std::wstring::npos,
      "new-store length mismatch must be distinguishable from backup metadata drift");
}
}
int main(){try{
  native_rename_preserves_identity_for_backup_and_short_store_names();
  native_rename_rejects_existing_destination_and_stale_source();
  native_rename_uses_the_verified_destination_directory();
  native_owned_cleanup_accepts_the_current_post_rename_identity();
  native_identity_rejection_explains_drift_without_disclosing_the_path();
  std::cout<<"PASS native BCD handle-bound rename and rejection boundaries\n";return 0;
}catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}}
