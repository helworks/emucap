#!/system/bin/sh
# usage (as the app uid): run-as <pkg> sh /data/local/tmp/helworks-pause-memhash.sh <pid>
# Prints one line per readable+writable mapping of <pid>:
#   R <start>-<end> <perms> <size> <bytes_read> <sha256> <path>
# bytes_read < size means the region (or part of it) could not be read through /proc/<pid>/mem.
pid=$1
while read -r range perms off dev inode path; do
  case "$perms" in
    rw*)
      s=$((0x${range%-*})); e=$((0x${range#*-})); n=$(( (e - s) / 4096 ))
      out=$( (dd if=/proc/$pid/mem bs=4096 skip=$((s / 4096)) count=$n | sha256sum) 2>&1 )
      h=$(printf '%s\n' "$out" | grep -E '^[0-9a-f]{64}' | cut -d' ' -f1)
      b=$(printf '%s\n' "$out" | grep -E 'bytes' | sed -E 's/^([0-9]+) bytes.*/\1/' | tail -n1)
      echo "R $range $perms $((e - s)) ${b:-0} ${h:-none} $path"
      ;;
  esac
done < /proc/$pid/maps
echo "END"
