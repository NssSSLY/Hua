"""Contract and source-free archive checks for std.time Step 1.3."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile


PROGRAM = """
import std.time as time
import std.strings as strings
import std.test as test

async fn in_task(zone time.Zone, layout time.Layout) string {
    return unwrap(time.format_in(-1,layout,zone))
}
async fn pass_zone(zone time.Zone) time.Zone {
    return zone
}

fn cases(ny time.Zone, sh time.Zone, utc time.Zone) {
    let date = unwrap(time.compile_layout("%Y-%m-%d %H:%M"))
    let precise = unwrap(time.compile_layout("%Y-%m-%d %H:%M:%S.%f %::z%%"))
    let office = unwrap(time.parse_in("2024-01-15 09:00",date,ny))
    test.equal(unwrap(time.format_in(office,date,sh)),"2024-01-15 22:00")
    test.equal(unwrap(time.offset_seconds(0,sh)),28800)
    test.equal(unwrap(time.offset_seconds(office,unwrap(time.load_zone("US/Eastern")))),-18000)
    test.equal(unwrap(time.format_rfc3339_in(-1,utc)),"1969-12-31T23:59:59.999Z")
    test.equal(unwrap(time.format_rfc3339_in(office,ny)),"2024-01-15T09:00:00-05:00")

    let fold = unwrap(time.parse_candidates("2024-11-03 01:30",date,ny))
    test.equal(len(fold),2)
    test.equal(time.format_rfc3339(fold[0]),"2024-11-03T05:30:00Z")
    test.equal(time.format_rfc3339(fold[1]),"2024-11-03T06:30:00Z")
    test.assert(strings.starts_with(unwrap_err(time.parse_in("2024-11-03 01:30",date,ny)),"TIME_AMBIGUOUS"),"fold")
    let gap = unwrap(time.parse_candidates("2024-03-10 02:30",date,ny))
    test.equal(len(gap),0)
    test.assert(strings.starts_with(unwrap_err(time.parse_in("2024-03-10 02:30",date,ny)),"TIME_NONEXISTENT"),"gap")
    let offset = unwrap(time.compile_layout("%Y-%m-%d %H:%M %:z"))
    let compact = unwrap(time.compile_layout("%Y-%m-%d %H:%M %z"))
    test.equal(unwrap(time.parse_in("2024-11-03 01:30 -04:00",offset,ny)),fold[0])
    test.equal(unwrap(time.parse_in("2024-11-03 01:30 -0500",compact,ny)),fold[1])
    test.assert(strings.starts_with(unwrap_err(time.parse_in("2024-11-03 01:30 -06:00",offset,ny)),"TIME_OFFSET_MISMATCH"),"offset")
    test.equal(len(unwrap(time.parse_candidates("2024-03-10 02:30 -05:00",offset,ny))),0)

    let kat = unwrap(time.load_zone("Asia/Kathmandu"))
    test.equal(unwrap(time.offset_seconds(office,kat)),20700)
    let lhi = unwrap(time.load_zone("Australia/Lord_Howe"))
    let half = unwrap(time.parse_candidates("2024-04-07 01:45",date,lhi))
    test.equal(len(half),2)
    test.equal(half[1]-half[0],1800000)
    let future = unwrap(time.parse_in("2099-08-01 12:00",date,ny))
    test.equal(unwrap(time.offset_seconds(future,ny)),-14400)
    let future_south = unwrap(time.parse_in("2099-01-01 12:00",date,lhi))
    test.equal(unwrap(time.offset_seconds(future_south,lhi)),39600)
    let historical = unwrap(time.parse_iso8601("18000101T000000Z"))
    test.equal(unwrap(time.offset_seconds(historical,sh)),29143)
    let roundtrip = unwrap(time.format_in(historical,precise,sh))
    test.equal(roundtrip,"1800-01-01 08:05:43.000 +08:05:43%")
    test.equal(unwrap(time.parse_in(roundtrip,precise,sh)),historical)
    test.assert(strings.starts_with(unwrap_err(time.format_rfc3339_in(historical,sh)),"TIME_OFFSET_PRECISION"),"historical seconds")

    test.equal(unwrap(time.parse_iso8601("20240115T093000,123999999-0500")),unwrap(time.parse_iso8601("2024-01-15T09:30:00.123-05:00")))
    test.equal(unwrap(time.parse_in("1969-12-31",unwrap(time.compile_layout("%Y-%m-%d")),utc)),-86400000)
    test.assert(strings.starts_with(unwrap_err(time.parse_iso8601("2024-02-30T00:00:00Z")),"TIME_RANGE"),"invalid date")
    test.assert(strings.starts_with(unwrap_err(time.parse_iso8601("2024-01-01T00:00:60Z")),"TIME_RANGE"),"leap second")
    test.assert(strings.starts_with(unwrap_err(time.parse_iso8601("20240101T00:00:00Z")),"TIME_SYNTAX"),"mixed ISO")
    test.assert(strings.starts_with(unwrap_err(time.parse_iso8601("2024-01-01T00:00:00")),"TIME_SYNTAX"),"unqualified ISO")
    test.assert(strings.starts_with(unwrap_err(time.parse_iso8601("0001-01-01T00:00:00+01:00")),"TIME_RANGE"),"lower bound")
    test.assert(strings.starts_with(unwrap_err(time.parse_iso8601("9999-12-31T23:59:59-01:00")),"TIME_RANGE"),"upper bound")
    test.assert(strings.starts_with(unwrap_err(time.parse_in("0001-01-01 00:00",date,sh)),"TIME_RANGE"),"local lower bound")
    test.assert(strings.starts_with(unwrap_err(time.compile_layout("%z %::z")),"TIME_LAYOUT"),"duplicate field")
    test.assert(strings.starts_with(unwrap_err(time.compile_layout("%Y%")),"TIME_LAYOUT"),"dangling directive")
    test.assert(strings.starts_with(unwrap_err(time.compile_layout("%Q")),"TIME_LAYOUT"),"unknown directive")
    test.assert(strings.starts_with(unwrap_err(time.load_zone("asia/shanghai")),"TIME_ZONE_UNKNOWN"),"case-sensitive zone")
    test.assert(strings.starts_with(unwrap_err(time.load_zone("../UTC")),"TIME_ZONE_UNKNOWN"),"invalid zone name")
    let clock = unwrap(time.compile_layout("%H:%M"))
    test.equal(unwrap(time.format_in(-1,clock,utc)),"23:59")
    test.assert(strings.starts_with(unwrap_err(time.parse_in("23:59",clock,utc)),"TIME_LAYOUT"),"layout missing date")
    test.assert(strings.starts_with(unwrap_err(time.parse_in("2024-11-03 1:30",date,ny)),"TIME_SYNTAX"),"width")
    let child = in_task(clone(utc),clone(precise))
    test.equal(await child,"1969-12-31 23:59:59.999 +00:00:00%")
    let zone_child = pass_zone(ny)
    let copied = await zone_child
    test.equal(unwrap(time.offset_seconds(office,copied)),-18000)
}

fn main() {
    cases(unwrap(time.load_zone("America/New_York")),unwrap(time.load_zone("Asia/Shanghai")),time.utc())
    let local = unwrap(time.local_zone())
    let stamp = time.unix_ms()
    let show = unwrap(time.format_rfc3339_in(stamp,local))
    test.equal(unwrap(time.parse_rfc3339(show)),stamp)
    print("time 1.3 OK")
}
"""


def run(*command, env=None, timeout=120):
    result = subprocess.run(command, env=env, check=False, capture_output=True,
                            encoding="utf-8", timeout=timeout)
    assert result.returncode == 0, (command, result.returncode, result.stdout, result.stderr)
    return result.stdout.strip()


def header_version(path):
    magic, version = struct.unpack("<8sI",path.read_bytes()[:12])
    assert magic[:4] == b"HUAB"
    return version


def main():
    hua = Path(sys.argv[1]).resolve()
    sdk = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else None
    with tempfile.TemporaryDirectory(prefix="hua-time-1p3-") as temp:
        work = Path(temp)
        source = work / "time_contract.hua"
        archive = source.with_suffix(".huab")
        source.write_text(PROGRAM,encoding="utf-8")
        assert run(hua,"interpret",source) == "time 1.3 OK"
        assert run(hua,"run",source) == "time 1.3 OK"
        task_source = Path(__file__).with_name("fixtures") / "time_task_payload.hua"
        task_expected = "0\n1970-01-01 00:00\n1969-12-31 23:59"
        assert run(hua,"run",task_source) == task_expected
        if os.name == "nt":
            task_native = work / "time_task_payload.cpp"
            run(hua,"native",task_source,"-o",task_native)
            assert task_native.is_file()
        run(hua,"build",source,"-o",archive)
        assert header_version(archive) == 37
        downgraded = work / "downgraded.huab"
        image = bytearray(archive.read_bytes())
        struct.pack_into("<I",image,8,36)
        downgraded.write_bytes(image)
        rejected = subprocess.run([hua,"check",downgraded],capture_output=True,encoding="utf-8",timeout=15)
        assert rejected.returncode != 0 and "error[E6002]" in rejected.stderr, rejected.stderr
        hidden = source.rename(source.with_suffix(".hidden"))
        assert run(hua,"run",archive) == "time 1.3 OK"
        hidden.rename(source)
        if sdk:
            env = dict(os.environ,HUA_HOME=str(sdk))
            other = work / "selfhost.huab"
            generator = sdk / "lib/compiler/hua-archive.exe"
            if generator.is_file():
                receipt = json.loads(run(generator,source,other,env=env))
                assert receipt["status"] == "ok" and receipt["format"] == 37, receipt
                task_archive = work / "time-task.huab"
                task_receipt = json.loads(run(generator,task_source,task_archive,env=env))
                assert task_receipt["status"] == "ok" and task_receipt["format"] == 37, task_receipt
                assert run(hua,"run",task_archive,env=env) == task_expected
            else:
                driver = sdk / "src/compiler/compiler_main.hua"
                run(hua,"run",driver,"--execution-profile","compiler","--","build",source,"-o",other,env=env)
            assert header_version(other) == 37
            hidden = source.rename(source.with_suffix(".hidden"))
            assert run(hua,"run",other,env=env) == "time 1.3 OK"
            hidden.rename(source)
            assert run(hua,"run","--release",source,env=env,timeout=600) == "time 1.3 OK"
            assert run(hua,"run","--release",task_source,env=env,timeout=600) == task_expected
        print(f"std.time 1.3 passed on {5 if sdk else 3} execution paths")


if __name__ == "__main__":
    main()
