#pragma once
namespace {
struct WimContent final {
  std::vector<UniqueHandle> parents;
  UniqueHandle projection,content;
};
WimContent read_wim_content(const std::filesystem::path& mount,const std::filesystem::path& requested){
  WimContent result;const auto path=requested.lexically_normal();
  auto relative=path.lexically_relative(mount.lexically_normal());
  check(!relative.empty()&&!relative.is_absolute(),"WIM file stays inside exact mount");
  for(const auto& component:relative){check(component!=L".."&&component!=L".","no traversal in WIM content path");}
  for(auto parent=path.parent_path();;parent=parent.parent_path()){
    check(result.parents.size()<256U,"bounded WIM content ancestors");
    UniqueHandle directory(CreateFileW(parent.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
        nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS,nullptr));
    FILE_ATTRIBUTE_TAG_INFO tag{};
    check(directory.valid()&&GetFileInformationByHandleEx(directory.get(),FileAttributeTagInfo,&tag,sizeof(tag))&&
        (tag.FileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0U&&(tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U,
        "all WIM content ancestors are held ordinary directories");
    result.parents.push_back(std::move(directory));if(parent==mount.lexically_normal()){break;}
  }
  result.projection.reset(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
      FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
  FILE_ATTRIBUTE_TAG_INFO tag{};FILE_ID_INFO before{},after{};
  check(result.projection.valid()&&GetFileInformationByHandleEx(result.projection.get(),FileAttributeTagInfo,&tag,sizeof(tag))&&
      GetFileInformationByHandleEx(result.projection.get(),FileIdInfo,&before,sizeof(before))&&
      (tag.FileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_DEVICE))==0U&&
      ((tag.FileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)==0U||tag.ReparseTag==IO_REPARSE_TAG_WIM),
      "only ordinary files or exact WIM projection tags are readable");
  result.content.reset(CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
  check(result.content.valid()&&GetFileInformationByHandleEx(result.content.get(),FileIdInfo,&after,sizeof(after))&&
      before.VolumeSerialNumber==after.VolumeSerialNumber&&
      std::memcmp(before.FileId.Identifier,after.FileId.Identifier,sizeof(before.FileId.Identifier))==0,
      "content reader has original held WIM file identity");
  std::vector<wchar_t> buffer(32768U);const auto count=GetFinalPathNameByHandleW(result.content.get(),buffer.data(),
      static_cast<DWORD>(buffer.size()),VOLUME_NAME_DOS);
  check(count>0U&&count<buffer.size(),"bounded WIM content final path");
  std::wstring final(buffer.data(),count);if(final.starts_with(L"\\\\?\\")){final.erase(0U,4U);}
  check(_wcsicmp(final.c_str(),path.c_str())==0,"content read cannot follow an unrelated path");return result;
}
}
