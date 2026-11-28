//! Build a complete resource directory before replacing the previous output.

use anyhow::{bail, Context, Result};
use sha2::{Digest, Sha256};
use std::collections::BTreeMap;
use std::path::{Path, PathBuf};
use std::time::{SystemTime, UNIX_EPOCH};

const INVENTORY: &str = "resource-sha256.json";
type Inventory = BTreeMap<String, String>;

pub(crate) struct OutputStage {
    target: PathBuf,
    stage: PathBuf,
    backup: PathBuf,
}

impl OutputStage {
    pub(crate) fn new(target: &Path) -> Result<Self> {
        let name = target
            .file_name()
            .and_then(|name| name.to_str())
            .context("资源输出目录必须有有效目录名")?;
        let parent = target.parent().context("资源输出目录没有父目录")?;
        std::fs::create_dir_all(parent)?;
        let parent = parent.canonicalize()?;
        let target = parent.join(name);
        Self::check_target(&target)?;
        let nonce = format!(
            "{}-{}",
            std::process::id(),
            SystemTime::now().duration_since(UNIX_EPOCH)?.as_nanos()
        );
        let stage = parent.join(format!(".{name}.staging-{nonce}"));
        let backup = parent.join(format!(".{name}.backup-{nonce}"));
        // Exclusive creation means Drop only ever removes the directory owned
        // by this run. Both temporary paths are siblings of the resolved target.
        std::fs::create_dir(&stage)?;
        Ok(Self {
            target,
            stage,
            backup,
        })
    }

    fn check_target(target: &Path) -> Result<()> {
        if let Ok(metadata) = target.symlink_metadata() {
            if metadata.file_type().is_symlink() || !metadata.is_dir() {
                bail!("资源输出目标必须是普通目录: {}", target.display());
            }
            // Only replace the generated pack tree, never an arbitrary project,
            // cache, or document directory accidentally selected in config.
            for entry in std::fs::read_dir(&target)? {
                let entry = entry?;
                let file_type = entry.file_type()?;
                if file_type.is_file() && entry.file_name() == INVENTORY {
                    continue;
                }
                if !file_type.is_dir()
                    || !matches!(
                        entry.file_name().to_str(),
                        Some("release" | "beta" | "netease" | "old2new")
                    )
                {
                    bail!(
                        "输出目录包含非资源包内容，拒绝整目录替换: {}",
                        entry.path().display()
                    );
                }
            }
        }
        Ok(())
    }

    pub(crate) fn path(&self) -> &Path {
        &self.stage
    }
    pub(crate) fn target(&self) -> &Path {
        &self.target
    }

    pub(crate) fn preserve_unselected(&self, editions: &[String]) -> Result<()> {
        for edition in ["release", "beta", "netease"] {
            let source = self.target.join(edition);
            if source.is_dir() && !editions.iter().any(|selected| selected == edition) {
                copy_directory(&source, &self.stage.join(edition), None)?;
            }
        }
        Ok(())
    }

    pub(crate) fn write_inventory(&self) -> Result<()> {
        let mut inventory = Inventory::new();
        collect_inventory(&self.stage, "", &mut inventory)?;
        std::fs::write(
            self.stage.join(INVENTORY),
            serde_json::to_vec_pretty(&inventory)?,
        )?;
        Ok(())
    }

    pub(crate) fn copy_snapshot(&self, source: &Path) -> Result<()> {
        Self::check_target(source)?;
        let inventory = source.join(INVENTORY);
        let expected: Inventory = serde_json::from_slice(
            &std::fs::read(&inventory)
                .with_context(|| format!("缺少完整生成的文件清单: {}", inventory.display()))?,
        )
        .with_context(|| format!("生成文件清单无效: {}", inventory.display()))?;
        for entry in std::fs::read_dir(source)? {
            let entry = entry?;
            if entry.file_name() == INVENTORY {
                continue;
            }
            copy_directory(
                &entry.path(),
                &self.stage.join(entry.file_name()),
                Some("json"),
            )?;
        }
        let mut actual = Inventory::new();
        collect_inventory(&self.stage, "", &mut actual)?;
        for (path, checksum) in &expected {
            match actual.get(path) {
                None => bail!("生成资源缺少清单中的文件: {path}"),
                Some(found) if found != checksum => bail!("生成资源与清单摘要不符: {path}"),
                Some(_) => {}
            }
        }
        if let Some(path) = actual.keys().find(|path| !expected.contains_key(*path)) {
            bail!("生成资源包含清单之外的文件: {path}");
        }
        Ok(())
    }

    pub(crate) fn publish(self) -> Result<()> {
        Self::check_target(&self.target)?;
        if self.backup.try_exists()? {
            bail!("输出备份目录已存在: {}", self.backup.display());
        }
        let had_previous = self.target.try_exists()?;
        if had_previous {
            std::fs::rename(&self.target, &self.backup)
                .with_context(|| format!("保留旧资源输出失败: {}", self.target.display()))?;
        }
        if let Err(error) = std::fs::rename(&self.stage, &self.target) {
            if had_previous {
                std::fs::rename(&self.backup, &self.target).with_context(|| {
                    format!(
                        "资源替换失败({error})，旧输出保留在{}但回滚失败",
                        self.backup.display()
                    )
                })?;
            }
            return Err(error).context("发布已验证资源输出失败，旧输出已恢复");
        }
        if had_previous {
            // This path is the old generated tree renamed above, never an
            // independently supplied recursive deletion target.
            if let Err(error) = std::fs::remove_dir_all(&self.backup) {
                tracing::warn!(
                    "新资源输出已完成，旧备份清理失败，保留于{}: {error}",
                    self.backup.display()
                );
            }
        }
        Ok(())
    }
}

fn collect_inventory(root: &Path, prefix: &str, inventory: &mut Inventory) -> Result<()> {
    for entry in std::fs::read_dir(root)? {
        let entry = entry?;
        let name = entry.file_name();
        let name = name.to_str().context("资源文件名不是 UTF-8")?;
        let relative = format!("{prefix}{name}");
        let file_type = entry.file_type()?;
        if file_type.is_dir() {
            collect_inventory(&entry.path(), &format!("{relative}/"), inventory)?;
        } else if file_type.is_file() && entry.path().extension() == Some("json".as_ref()) {
            let digest = Sha256::digest(std::fs::read(entry.path())?);
            inventory.insert(relative, hex::encode(digest));
        } else {
            bail!("资源目录包含非普通 JSON 文件: {}", entry.path().display());
        }
    }
    Ok(())
}

fn copy_directory(source: &Path, target: &Path, extension: Option<&str>) -> Result<()> {
    std::fs::create_dir(target)?;
    for entry in std::fs::read_dir(source)? {
        let entry = entry?;
        let output = target.join(entry.file_name());
        if entry.file_type()?.is_dir() {
            copy_directory(&entry.path(), &output, extension)?;
        } else if entry.file_type()?.is_file() {
            if extension.is_some_and(|extension| output.extension() != Some(extension.as_ref())) {
                bail!("资源目录包含非 JSON 文件: {}", entry.path().display());
            }
            std::fs::copy(entry.path(), output)?;
        } else {
            bail!("旧资源输出包含非普通文件或目录: {}", entry.path().display());
        }
    }
    Ok(())
}

impl Drop for OutputStage {
    fn drop(&mut self) {
        if self.stage.exists() {
            if let Err(error) = std::fs::remove_dir_all(&self.stage) {
                tracing::warn!(
                    "临时资源输出清理失败，保留于{}: {error}",
                    self.stage.display()
                );
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    struct Fixture(PathBuf);
    impl Fixture {
        fn new() -> Self {
            let root = std::env::temp_dir().join(format!(
                "chelper-output-test-{}-{}",
                std::process::id(),
                SystemTime::now()
                    .duration_since(UNIX_EPOCH)
                    .unwrap()
                    .as_nanos()
            ));
            std::fs::create_dir(&root).unwrap();
            Self(root)
        }
    }
    impl Drop for Fixture {
        fn drop(&mut self) {
            assert!(self.0.starts_with(std::env::temp_dir()));
            assert!(self
                .0
                .file_name()
                .unwrap()
                .to_string_lossy()
                .starts_with("chelper-output-test-"));
            std::fs::remove_dir_all(&self.0).unwrap();
        }
    }

    #[test]
    fn failed_generation_preserves_previous_output() {
        let fixture = Fixture::new();
        let target = fixture.0.join("pack");
        std::fs::create_dir_all(target.join("release")).unwrap();
        std::fs::write(target.join("release/previous"), "old").unwrap();
        let stage_path;
        {
            let stage = OutputStage::new(&target).unwrap();
            stage_path = stage.path().to_path_buf();
            std::fs::write(stage.path().join("partial"), "new").unwrap();
            // An error before publish drops only the private staged files.
        }
        assert_eq!(
            std::fs::read_to_string(target.join("release/previous")).unwrap(),
            "old"
        );
        assert!(!stage_path.exists());
    }

    #[test]
    fn successful_generation_replaces_only_a_managed_output() {
        let fixture = Fixture::new();
        let target = fixture.0.join("pack");
        std::fs::create_dir_all(target.join("release")).unwrap();
        std::fs::write(target.join("release/previous"), "old").unwrap();
        let stage = OutputStage::new(&target).unwrap();
        std::fs::create_dir(stage.path().join("beta")).unwrap();
        std::fs::write(stage.path().join("beta/current"), "new").unwrap();
        stage.publish().unwrap();
        assert!(!target.join("release").exists());
        assert_eq!(
            std::fs::read_to_string(target.join("beta/current")).unwrap(),
            "new"
        );
        std::fs::write(target.join("notes.md"), "user notes").unwrap();
        assert!(OutputStage::new(&target).is_err());
        assert!(target.join("notes.md").exists());
    }

    #[test]
    fn partial_generation_preserves_unselected_editions() {
        let fixture = Fixture::new();
        let target = fixture.0.join("pack");
        std::fs::create_dir_all(target.join("release")).unwrap();
        std::fs::write(target.join("release/previous"), "unchanged").unwrap();
        let stage = OutputStage::new(&target).unwrap();
        stage.preserve_unselected(&["beta".into()]).unwrap();
        std::fs::create_dir(stage.path().join("beta")).unwrap();
        std::fs::write(stage.path().join("beta/current"), "new").unwrap();
        stage.publish().unwrap();
        assert_eq!(
            std::fs::read_to_string(target.join("release/previous")).unwrap(),
            "unchanged"
        );
        assert_eq!(
            std::fs::read_to_string(target.join("beta/current")).unwrap(),
            "new"
        );
    }

    #[test]
    fn sync_rejects_missing_or_changed_files_without_replacing_the_snapshot() {
        let fixture = Fixture::new();
        let source = fixture.0.join("generated");
        let snapshot = fixture.0.join("resources");
        let stale = snapshot.join("netease/vanilla/id/controlScheme.json");
        crate::write_crlf(&stale, "{}").unwrap();

        let generation = OutputStage::new(&source).unwrap();
        for edition in ["release", "beta", "netease"] {
            for branch in ["vanilla", "experiment"] {
                let pack = generation.path().join(edition).join(branch);
                crate::manifest::write_manifest(&pack, edition, branch, "1.2.3").unwrap();
                for file in [
                    "id/block.json",
                    "command/execute.json",
                    "suggestion_media.json",
                ] {
                    crate::write_crlf(&pack.join(file), "{}").unwrap();
                }
            }
        }
        let legacy = "old2new/blockFixData.json";
        let command = "release/vanilla/command/give.json";
        crate::write_crlf(&generation.path().join(legacy), "{}").unwrap();
        crate::write_crlf(&generation.path().join(command), r#"{"name":["give"]}"#).unwrap();
        generation.write_inventory().unwrap();
        generation.publish().unwrap();

        let sync = || crate::pipeline::sync_snapshot(&fixture.0, &source);
        let inventory_path = source.join(INVENTORY);
        let inventory = std::fs::read(&inventory_path).unwrap();
        std::fs::remove_file(&inventory_path).unwrap();
        assert!(sync().unwrap_err().to_string().contains("缺少完整生成"));
        assert!(stale.is_file());
        std::fs::write(&inventory_path, inventory).unwrap();

        let command_path = source.join(command);
        let contents = std::fs::read(&command_path).unwrap();
        std::fs::remove_file(&command_path).unwrap();
        assert!(sync().unwrap_err().to_string().contains(command));
        assert!(stale.is_file());
        std::fs::write(&command_path, "{}").unwrap();
        assert!(sync().unwrap_err().to_string().contains("摘要不符"));
        assert!(stale.is_file());
        std::fs::write(&command_path, contents).unwrap();

        let unexpected = source.join("release/vanilla/extra.json");
        std::fs::write(&unexpected, "{}").unwrap();
        assert!(sync().unwrap_err().to_string().contains("清单之外"));
        assert!(stale.is_file());
        std::fs::remove_file(unexpected).unwrap();

        sync().unwrap();
        assert!(!stale.exists());
        let manifest = "beta/experiment/manifest.json";
        assert_eq!(
            std::fs::read(snapshot.join(manifest)).unwrap(),
            std::fs::read(source.join(manifest)).unwrap()
        );
        assert!(snapshot.join(legacy).is_file());
        assert!(snapshot.join(command).is_file());
        assert!(!snapshot.join(INVENTORY).exists());
    }

    #[test]
    fn new_id_source_failure_cannot_overwrite_the_previous_package() {
        let fixture = Fixture::new();
        let target = fixture.0.join("pack");
        std::fs::create_dir_all(target.join("release")).unwrap();
        std::fs::write(target.join("release/previous"), "valid previous package").unwrap();
        let cfg = crate::config::Config {
            project_root: fixture.0.clone(),
            command_wiki_dir: fixture.0.join("wiki"),
            command_docs_dir: fixture.0.join("docs"),
            ..Default::default()
        };
        let owner = cfg
            .project_root
            .join("resources/release/vanilla/command/demo.json");
        std::fs::create_dir_all(owner.parent().unwrap()).unwrap();
        std::fs::write(
            owner,
            r#"{"node":{"<slot: Slot>":{"type":"NORMAL","key":"slots"}}}"#,
        )
        .unwrap();
        std::fs::create_dir_all(cfg.command_wiki_dir.join("demo")).unwrap();
        let document = crate::wiki_extract::parse_document("demo", "wiki", "示例。\n==参数==\n{{argument|slot|enum|be=1}}\n: 必须为以下其中之一：\n:* <code>known</code> — 有来源的槽位\n", 12).unwrap();
        std::fs::write(
            cfg.command_wiki_dir.join("demo/extracted.json"),
            serde_json::to_vec(&document).unwrap(),
        )
        .unwrap();
        let stage_path;
        {
            let stage = OutputStage::new(&target).unwrap();
            stage_path = stage.path().to_path_buf();
            let ids = stage.path().join("id");
            std::fs::create_dir(&ids).unwrap();
            std::fs::write(ids.join("slots.json"), r#"{"id":"slots","type":"normal","content":[{"name":"known"},{"name":"new","description":"上游新条目的旧猜测"}]}"#).unwrap();
            let error =
                crate::wiki_catalog::refresh_generated_catalogs(&cfg, &ids, "release", "vanilla")
                    .unwrap_err();
            assert!(error.to_string().contains("release/vanilla/slots"));
            assert!(error.to_string().contains("new"));
            let proposal: serde_json::Value = serde_json::from_str(
                &std::fs::read_to_string(
                    cfg.command_docs_dir
                        .join("generated_catalogs/release/vanilla/slots.json"),
                )
                .unwrap(),
            )
            .unwrap();
            assert!(proposal["content"][1].get("description").is_none());
        }
        assert!(!stage_path.exists());
        assert_eq!(
            std::fs::read_to_string(target.join("release/previous")).unwrap(),
            "valid previous package"
        );
    }
}
